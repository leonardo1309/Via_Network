// Nucleo compartido de "convertir un pago confirmado en una recarga on-chain" — lo usan tanto el
// webhook de Wompi (recharge.ts) como la recarga manual del administrador (manualRecharge.ts).
// Separado para que ambos caminos disparen EXACTAMENTE la misma transaccion y la misma
// deduplicacion local, sin importar como se entero el backend del pago.
import { encodeFunctionData, keccak256, parseUnits, toHex } from "viem";
import { operatorAbi } from "./abi.js";
import { feeCurrencyAddress, operatorAddress, publicClient, walletClient } from "./chain.js";
import { loadJson, saveJson } from "./jsonStore.js";

const PROCESSED_PAYMENTS_FILE = process.env.PROCESSED_PAYMENTS_FILE ?? "./data/processed-payments.json";
const processedRefs = new Set<string>(loadJson<string[]>(PROCESSED_PAYMENTS_FILE, []));

/** Deduplicacion LOCAL: solo evita reenviar una transaccion de mas. La proteccion real es
 * VIA_Operator.recharge(), que revierte con VIA_Operator__PagoYaProcesado si esto fallara. */
export function isProcessed(reference: string): boolean {
  return processedRefs.has(reference);
}

function markProcessed(reference: string): void {
  processedRefs.add(reference);
  saveJson(PROCESSED_PAYMENTS_FILE, [...processedRefs]);
}

function paymentRefToBytes32(reference: string): `0x${string}` {
  return keccak256(toHex(reference));
}

/**
 * Envia VIA_Operator.recharge() on-chain y marca la referencia como procesada.
 * @dev encodeFunctionData + sendTransaction, NO writeContract: mismo patron que
 * relayer/src/index.ts para que `feeCurrency` (fee abstraction CIP-64) se respete de verdad.
 * @param wallet Wallet del pasajero a recargar.
 * @param copAmount Monto en pesos enteros (se convierte a la unidad minima de VIAN, 18 decimales).
 * @param reference Identificador unico de este pago — el id de transaccion de la pasarela, o algo
 * que el administrador haya anotado a mano en una recarga manual.
 * @return Hash de la transaccion enviada.
 */
export async function submitRecharge(
  wallet: `0x${string}`,
  copAmount: number,
  reference: string
): Promise<`0x${string}`> {
  const copAmountWei = parseUnits(copAmount.toString(), 18); // 1 VIAN = 1 COP, 18 decimales

  const data = encodeFunctionData({
    abi: operatorAbi,
    functionName: "recharge",
    args: [wallet, copAmountWei, paymentRefToBytes32(reference)],
  });

  // Pedir maxFeePerGas/maxPriorityFeePerGas frescos y sumarles 20% de margen, en vez de dejar que
  // sendTransaction los estime solo -- confirmado en vivo contra Celo Sepolia real: sin esto, la
  // estimacion automatica a veces queda por debajo del base fee del bloque un instante despues
  // ("max fee per gas less than block base fee"), y la transaccion nunca sale. Es la misma
  // inestabilidad de gas price ya documentada del lado del firmware (ver CLAUDE.md / main.cpp
  // getNonceAndGasPrice) -- mismo problema, misma solucion: pedir el dato justo antes de firmar,
  // con margen, en vez de confiar en un valor calculado con antelacion.
  const fees = await publicClient.estimateFeesPerGas();
  const maxFeePerGas = (fees.maxFeePerGas * 120n) / 100n;
  const maxPriorityFeePerGas = (fees.maxPriorityFeePerGas * 120n) / 100n;

  const hash = await walletClient.sendTransaction({
    to: operatorAddress,
    data,
    feeCurrency: feeCurrencyAddress,
    maxFeePerGas,
    maxPriorityFeePerGas,
  });

  markProcessed(reference);
  return hash;
}
