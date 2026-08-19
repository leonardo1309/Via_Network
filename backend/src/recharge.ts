// Webhook de recarga: Wompi (pasarela de Bancolombia) confirma un pago en pesos — tarjeta, PSE o
// Nequi hoy; Bre-B como metodo de COBRO todavia esta "proximamente" segun su propia documentacion,
// asi que no se puede depender de el para esto todavia (si en el futuro se habilita, es la misma
// forma: un evento transaction.updated mas). Esto dispara VIA_Operator.recharge() para mintear VIAN
// (o saldar deuda primero, si el pasajero tenia un prestamo de pasaje pendiente).
//
// EN EVALUACION, NO CONFIRMADO: todavia se esta decidiendo entre Wompi y Movii (que orquesta Bre-B
// contra ~218 entidades con una sola integracion) como el recaudo real — ver manualRecharge.ts,
// que es el camino que SI esta en uso mientras tanto. Este archivo queda listo tecnicamente (firma
// y endpoint verificados contra la documentacion real de Wompi) pero no se activa hasta confirmar
// tarifas y dar de alta la cuenta comercial.
//
// Esquema de firma y endpoint de verificacion confirmados contra la documentacion real de Wompi
// (docs.wompi.co/en/docs/colombia/eventos/ y .../seguimiento-de-transacciones/) — no son un
// placeholder generico. Los NUMEROS de comisión (variables por volumen, "cotizacion
// personalizada" segun Wompi) y el alta como comercio siguen siendo un paso de negocio, no de
// codigo — ver la conversacion de diseño para el detalle.
import { Router } from "express";
import { createHash, timingSafeEqual } from "node:crypto";
import { isProcessed, submitRecharge } from "./rechargeCore.js";

const WOMPI_EVENTS_SECRET = process.env.WOMPI_EVENTS_SECRET;
const WOMPI_PUBLIC_KEY = process.env.WOMPI_PUBLIC_KEY;
// Sandbox por defecto a proposito: apuntar a produccion (y mover dinero real) tiene que ser una
// decision explicita en el .env, nunca el default silencioso.
const WOMPI_API_BASE_URL = process.env.WOMPI_API_BASE_URL ?? "https://sandbox.wompi.co";
// Piso de recarga: con comision porcentual + fija, un monto chico pierde un porcentaje enorme en
// comisiones (la misma razon por la que se abandono el onramp de El Dorado). Con los montos ya
// sugeridos en el frontend ($10.000/$20.000/$50.000), $10.000 es donde la comision deja de ser
// absurda — ver el calculo en la conversacion de diseño. Ajustar cuando se confirme la tarifa real
// (o la de Movii, si termina siendo esa la elegida).
const MIN_RECHARGE_COP = Number(process.env.MIN_RECHARGE_COP ?? "10000");

/** Forma de un evento `transaction.updated` de Wompi — ver docs.wompi.co/en/docs/colombia/eventos/. */
interface WompiEvent {
  event: string;
  data: {
    transaction: {
      id: string;
      amount_in_cents: number;
      reference: string;
      status: "APPROVED" | "DECLINED" | "PENDING" | "VOIDED" | "ERROR";
      payment_method_type: string;
      customer_email?: string;
    };
  };
  signature: {
    properties: string[]; // rutas dentro de `data`, p.ej. ["transaction.id", "transaction.status", "transaction.amount_in_cents"]
    checksum: string;
  };
  timestamp: number;
  sent_at: string;
}

function getByPath(obj: unknown, path: string): string {
  const value = path.split(".").reduce<unknown>((acc, key) => (acc as Record<string, unknown> | undefined)?.[key], obj);
  return String(value);
}

/**
 * Verifica el checksum del evento: SHA256 de (valores de `signature.properties`, en orden,
 * concatenados sin separador) + `timestamp` + el secreto del dashboard de Wompi ("Secretos de
 * integracion tecnica"). Confirmado contra el ejemplo trabajado de la documentacion de Wompi —
 * no es un esquema generico inventado.
 */
function verifyWompiSignature(event: WompiEvent): boolean {
  if (!WOMPI_EVENTS_SECRET) {
    return false;
  }

  const concatenated =
    event.signature.properties.map((path) => getByPath(event.data, path)).join("") +
    event.timestamp +
    WOMPI_EVENTS_SECRET;

  const expected = createHash("sha256").update(concatenated).digest("hex");
  const expectedBuf = Buffer.from(expected, "hex");
  const gotBuf = Buffer.from(event.signature.checksum ?? "", "hex");
  return expectedBuf.length === gotBuf.length && timingSafeEqual(expectedBuf, gotBuf);
}

interface VerifiedPayment {
  wallet: `0x${string}`;
  copAmount: number; // pesos enteros
}

/**
 * Reconsulta la transaccion contra la API real de Wompi (GET /v1/transactions/{id}) en vez de
 * confiar en el estado que trae el webhook.
 * @dev La firma valida prueba que ESTE payload lo mando Wompi — no prueba que el estado siga
 * vigente ahora mismo. Una transaccion puede pasar a DECLINED/VOIDED despues del primer webhook
 * "APPROVED" (contracargo, reversion); esta consulta agarra el estado actual, no el de cuando se
 * disparo el evento.
 * @dev `wallet` viaja en `reference` (el campo que el comercio controla al crear el pago en
 * checkout/pago), no en un campo dedicado de Wompi — hay que asegurarse de que el checkout de la
 * MiniApp arme la referencia como "<wallet>:<algo-unico>" o similar antes de conectar esto de verdad.
 */
async function verifyPaymentWithGateway(event: WompiEvent): Promise<VerifiedPayment> {
  const { id, status } = event.data.transaction;

  const response = await fetch(`${WOMPI_API_BASE_URL}/v1/transactions/${id}`, {
    headers: { Authorization: `Bearer ${WOMPI_PUBLIC_KEY ?? ""}` },
  });
  if (!response.ok) {
    throw new Error(`Wompi respondio ${response.status} consultando la transaccion ${id}`);
  }

  const body = (await response.json()) as { data?: { status?: string; amount_in_cents?: number; reference?: string } };
  const real = body.data;
  if (!real || real.status !== "APPROVED") {
    throw new Error(`transaccion ${id} no esta aprobada (estado real: ${real?.status ?? "desconocido"})`);
  }
  if (status !== real.status) {
    console.warn(`[recharge] el webhook decia ${status} pero el estado actual es ${real.status} — se uso el actual`);
  }

  const wallet = real.reference?.split(":")[0];
  if (!wallet || !/^0x[0-9a-fA-F]{40}$/.test(wallet)) {
    throw new Error(`no se pudo extraer una wallet valida de la referencia "${real.reference}"`);
  }
  if (typeof real.amount_in_cents !== "number" || real.amount_in_cents <= 0) {
    throw new Error("monto invalido en la transaccion");
  }

  return { wallet: wallet as `0x${string}`, copAmount: Math.round(real.amount_in_cents / 100) };
}

export const rechargeRouter = Router();

rechargeRouter.post("/webhook/recharge", async (req, res) => {
  const event = req.body as WompiEvent;

  if (!verifyWompiSignature(event)) {
    res.status(401).json({ error: "firma invalida" });
    return;
  }
  if (event.event !== "transaction.updated") {
    res.json({ ok: true, note: "evento ignorado" }); // otros tipos de evento, nada que hacer aqui
    return;
  }

  const paymentRef = event.data.transaction.id;
  if (isProcessed(paymentRef)) {
    res.json({ ok: true, note: "ya procesado" });
    return;
  }

  try {
    const verified = await verifyPaymentWithGateway(event);

    if (verified.copAmount < MIN_RECHARGE_COP) {
      throw new Error(
        `recarga de $${verified.copAmount} COP por debajo del piso de $${MIN_RECHARGE_COP} ` +
          "(la comision de la pasarela se come un porcentaje absurdo por debajo de este monto)"
      );
    }

    const hash = await submitRecharge(verified.wallet, verified.copAmount, paymentRef);
    res.json({ ok: true, txHash: hash });
  } catch (err) {
    console.error("[recharge] fallo al procesar el webhook:", err);
    res.status(502).json({ error: (err as Error).message });
  }
});
