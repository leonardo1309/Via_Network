// Recarga manual: mientras se confirma cual pasarela usar de verdad (Wompi vs Movii — ver
// recharge.ts), este es el camino REAL en uso. El pasajero transfiere por Bre-B (o Nequi, o lo que
// sea) directo a la cuenta de Via; un administrador VE la transferencia en el banco y dispara esto
// a mano. Sin comision de pasarela, sin depender de ninguna integracion todavia sin resolver.
import { Router } from "express";
import { isProcessed, submitRecharge } from "./rechargeCore.js";

const ADMIN_SECRET = process.env.ADMIN_SECRET;

export const manualRechargeRouter = Router();

/**
 * POST /admin/recharge { wallet, copAmount, reference, note? } — protegido por X-Admin-Secret.
 * @dev Deliberadamente NO aplica el piso MIN_RECHARGE_COP de recharge.ts: ese piso existe para
 * absorber la comision fija de una pasarela, y una recarga manual no tiene ninguna — un solo
 * pasaje ($1.500) es una recarga manual perfectamente valida.
 * @dev `reference` es lo que evita procesar la misma transferencia bancaria dos veces si alguien
 * dispara esto por error — usar algo que identifique la transferencia real (p.ej. el numero o la
 * hora exacta que aparece en el extracto), no un valor inventado.
 */
manualRechargeRouter.post("/admin/recharge", async (req, res) => {
  if (!ADMIN_SECRET || req.header("X-Admin-Secret") !== ADMIN_SECRET) {
    res.status(401).json({ error: "no autorizado" });
    return;
  }

  const { wallet, copAmount, reference, note } = (req.body ?? {}) as {
    wallet?: unknown;
    copAmount?: unknown;
    reference?: unknown;
    note?: unknown;
  };

  if (typeof wallet !== "string" || !/^0x[0-9a-fA-F]{40}$/.test(wallet)) {
    res.status(400).json({ error: "wallet invalida" });
    return;
  }
  if (typeof copAmount !== "number" || copAmount <= 0) {
    res.status(400).json({ error: "copAmount invalido" });
    return;
  }
  if (typeof reference !== "string" || reference.length === 0) {
    res.status(400).json({
      error: "falta reference (algo que identifique esta transferencia bancaria real, para no duplicarla)",
    });
    return;
  }

  if (isProcessed(reference)) {
    res.json({ ok: true, note: "ya procesado" });
    return;
  }

  try {
    const hash = await submitRecharge(wallet as `0x${string}`, copAmount, reference);
    console.log(
      `[recarga manual] $${copAmount} COP -> ${wallet} (ref: ${reference}${typeof note === "string" ? `, nota: ${note}` : ""})`
    );
    res.json({ ok: true, txHash: hash });
  } catch (err) {
    console.error("[recarga manual] fallo:", err);
    res.status(502).json({ error: (err as Error).message });
  }
});
