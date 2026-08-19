// Liquidacion diaria: agrega los cobros (FarePaid) y los prestamos sin pagar (FareLoanIssued) por
// cooperativa, para generar el registro que dispara la transferencia bancaria real (Bre-B /
// transferencia estandar) — esa transferencia en si NO esta implementada todavia; esto es
// deliberadamente solo el calculo, para poder validarlo antes de conectar el pago real.
//
// La cadena es la unica fuente de verdad: se leen los eventos ya emitidos, nunca un balance
// mantenido aparte. Dos decisiones que vale la pena tener presentes:
//
// - Se agrupa por el `timestamp` que trae el propio evento, no por numero de bloque — evita tener
//   que resolver "que bloque corresponde a la medianoche de tal dia" con busqueda binaria.
// - Se lee hasta el tag 'finalized', no 'latest'. Celo es un L2 (OP Stack); el tramo mas reciente
//   de la cadena puede reorganizarse. Como la liquidacion es diaria y el giro bancario es T+1,
//   esperar a 'finalized' (~20 min en Celo Sepolia, medido contra Forno) no cuesta nada y evita
//   liquidar sobre un cobro que un reorg todavia podria borrar.
import { publicClient, deployBlock, operatorAddress } from "./chain.js";
import { operatorAbi, farePaidEvent, fareLoanIssuedEvent } from "./abi.js";
import { getOperatorInfo } from "./operators.js";

/** Bloques por peticion de eth_getLogs — mismo limite ya confirmado contra Forno en frontend/lib/config.ts. */
const LOGS_CHUNK_BLOCKS = 100_000n;

/** Colombia es UTC-5 todo el ano (no tiene horario de verano) — evita depender de una libreria de timezones. */
const COLOMBIA_UTC_OFFSET = "-05:00";

export interface OperatorSettlement {
  operatorId: number;
  nombre: string | undefined;
  cuentaBancaria: string | undefined;
  viajes: number;
  totalFareCop: number;
  totalLoanCop: number;
}

export interface DailySettlement {
  date: string;
  fromBlock: bigint;
  toBlock: bigint;
  operators: OperatorSettlement[];
  sinCooperativaAsignada: { viajes: number; totalFareCop: number };
}

/** Convierte un monto en la unidad minima de VIAN (18 decimales) a pesos enteros. */
function toWholeCop(weiAmount: bigint): number {
  return Number(weiAmount / 1_000_000_000_000_000_000n);
}

export async function computeSettlement(dateStr: string): Promise<DailySettlement> {
  const dayStartSec = Math.floor(Date.parse(`${dateStr}T00:00:00${COLOMBIA_UTC_OFFSET}`) / 1000);
  if (Number.isNaN(dayStartSec)) {
    throw new Error(`fecha invalida: ${dateStr} (se espera YYYY-MM-DD)`);
  }
  const dayEndSec = dayStartSec + 86_400;

  const finalizedBlock = await publicClient.getBlock({ blockTag: "finalized" });
  const toBlock = finalizedBlock.number;

  const operatorTotals = new Map<number, { viajes: number; fareWei: bigint; loanWei: bigint }>();
  let sinAsignarViajes = 0;
  let sinAsignarFareWei = 0n;

  // Cache de busId -> operatorId dentro de esta corrida: muchos eventos comparten el mismo bus.
  const busOperatorCache = new Map<bigint, number>();
  async function resolveOperatorId(busId: bigint): Promise<number> {
    const cached = busOperatorCache.get(busId);
    if (cached !== undefined) {
      return cached;
    }
    const operatorId = await publicClient.readContract({
      address: operatorAddress,
      abi: operatorAbi,
      functionName: "getBusOperator",
      args: [busId],
    });
    const id = Number(operatorId);
    busOperatorCache.set(busId, id);
    return id;
  }

  for (let fromBlock = deployBlock; fromBlock <= toBlock; fromBlock += LOGS_CHUNK_BLOCKS) {
    const chunkTo = fromBlock + LOGS_CHUNK_BLOCKS - 1n > toBlock ? toBlock : fromBlock + LOGS_CHUNK_BLOCKS - 1n;

    const [fareLogs, loanLogs] = await Promise.all([
      publicClient.getLogs({
        address: operatorAddress,
        event: farePaidEvent,
        fromBlock,
        toBlock: chunkTo,
      }),
      publicClient.getLogs({
        address: operatorAddress,
        event: fareLoanIssuedEvent,
        fromBlock,
        toBlock: chunkTo,
      }),
    ]);

    for (const log of fareLogs) {
      const { user, amount, busId, timestamp } = log.args;
      if (user === undefined || amount === undefined || busId === undefined || timestamp === undefined) {
        continue; // decode incompleto; no deberia pasar con la ABI declarada arriba
      }
      if (timestamp < BigInt(dayStartSec) || timestamp >= BigInt(dayEndSec)) {
        continue;
      }

      const operatorId = await resolveOperatorId(busId);
      if (operatorId === 0) {
        // 0 es el valor por defecto de un mapping sin asignar (setBusOperator nunca se llamo para
        // este bus) — se reporta aparte en vez de perderlo en silencio o inventarle una cooperativa.
        sinAsignarViajes++;
        sinAsignarFareWei += amount;
        continue;
      }

      const totals = operatorTotals.get(operatorId) ?? { viajes: 0, fareWei: 0n, loanWei: 0n };
      totals.viajes++;
      totals.fareWei += amount;
      operatorTotals.set(operatorId, totals);
    }

    for (const log of loanLogs) {
      const { busId, amount, timestamp } = log.args;
      if (busId === undefined || amount === undefined || timestamp === undefined) {
        continue;
      }
      if (timestamp < BigInt(dayStartSec) || timestamp >= BigInt(dayEndSec)) {
        continue;
      }

      const operatorId = await resolveOperatorId(busId);
      if (operatorId === 0) {
        continue; // ya se conto (o no) el fare correspondiente arriba; el prestamo sigue el mismo criterio
      }

      const totals = operatorTotals.get(operatorId) ?? { viajes: 0, fareWei: 0n, loanWei: 0n };
      totals.loanWei += amount;
      operatorTotals.set(operatorId, totals);
    }
  }

  const operators: OperatorSettlement[] = [...operatorTotals.entries()]
    .sort(([a], [b]) => a - b)
    .map(([operatorId, totals]) => {
      const info = getOperatorInfo(operatorId);
      return {
        operatorId,
        nombre: info?.nombre,
        cuentaBancaria: info?.cuentaBancaria,
        viajes: totals.viajes,
        totalFareCop: toWholeCop(totals.fareWei),
        totalLoanCop: toWholeCop(totals.loanWei),
      };
    });

  return {
    date: dateStr,
    fromBlock: deployBlock,
    toBlock,
    operators,
    sinCooperativaAsignada: { viajes: sinAsignarViajes, totalFareCop: toWholeCop(sinAsignarFareWei) },
  };
}
