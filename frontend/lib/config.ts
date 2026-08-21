import { celo, celoSepolia } from "viem/chains";

// "sepolia" para pruebas en Celo Sepolia, "mainnet" para Celo — mismo patron que relayer/src/chain.ts.
export const chain = process.env.NEXT_PUBLIC_CHAIN === "mainnet" ? celo : celoSepolia;

// No se valida aqui a nivel de modulo: Next.js evalua este archivo durante el build/SSR, y ahi
// las variables NEXT_PUBLIC_* del entorno de build pueden no estar presentes todavia. La UI valida
// con isConfigured() y muestra un aviso en vez de romper el build entero.
export const rpcUrl = process.env.NEXT_PUBLIC_RPC_URL ?? "";
export const operatorAddress = (process.env.NEXT_PUBLIC_OPERATOR_ADDRESS ?? "") as `0x${string}`;

export function isConfigured(): boolean {
  return rpcUrl.length > 0 && operatorAddress.length === 42;
}

// Bloque de despliegue del operador: piso absoluto para la busqueda de eventos. Ajustalo tras cada
// deploy nuevo.
export const DEPLOY_BLOCK = BigInt(process.env.NEXT_PUBLIC_DEPLOY_BLOCK ?? "0");

// Maximo de bloques por peticion de eth_getLogs. Forno rechaza rangos grandes con "Invalid
// parameters" — comprobado contra el RPC real: 100.000 pasa, 1.385.235 (el rango completo desde el
// deploy) falla. Como el error llegaba sin try/catch, el historial quedaba vacio en silencio.
export const LOGS_CHUNK_BLOCKS = 100_000n;

// Cuanto historial se busca hacia atras en la primera carga. A ~0.75 s por bloque en Celo Sepolia,
// 500.000 bloques son unos 4 dias. Despues de esa carga inicial solo se consultan los bloques
// nuevos, asi que el sondeo periodico cuesta una sola peticion.
export const FARES_LOOKBACK_BLOCKS = 500_000n;

// Etiqueta legible de cada tarifa. El indice es el `zoneId` que emite el evento FarePaid, que es un
// id de TARIFA (cuantas bandas recorrio el pasajero), no un lugar — debe coincidir con
// firmware/lib/via_core/via_fare.cpp y con el constructor de VIA_Operator.
export const TARIFF_LABELS: Record<string, string> = {
  "1": "Fraccion",
  "2": "1 banda",
  "3": "2 bandas",
  "4": "3 bandas",
};

export function tariffLabel(zoneId: bigint): string {
  return TARIFF_LABELS[zoneId.toString()] ?? `Tarifa ${zoneId.toString()}`;
}

// Nombres de las zonas del corredor. El indice es el id de LUGAR que emite FarePaid en
// originZone/destinationZone — debe coincidir con VIA_ZONES de firmware/lib/via_core/via_zones.cpp.
export const ZONE_NAMES: Record<string, string> = {
  "1": "Portal Norte",
  "2": "Chia",
  "3": "Cajica",
  "4": "Tabio",
};

export function zoneName(zoneId: bigint): string {
  return ZONE_NAMES[zoneId.toString()] ?? `Zona ${zoneId.toString()}`;
}

// VIAN es de circuito cerrado, 1 VIAN = 1 COP, 18 decimales fijos (ver src/VIAN.sol) — a diferencia
// del COPm de antes, no hace falta leer decimals() de la cadena: es una constante conocida en tiempo
// de compilacion. El pasajero nunca ve la palabra "VIAN" ni ningun nombre de token en la UI — para
// el, todo es simplemente pesos (ver celopedia.md: nada de jerga de "Gas"/"Tokens" de cara al usuario).
export const VIAN_DECIMALS = 18;

// Montos de recarga sugeridos, en pesos. Via los acota entre 10k y 50k porque con una pasarela de
// comision fija+porcentual una recarga mas chica pierde una fraccion absurda en la comision (ver
// backend/src/recharge.ts, MIN_RECHARGE_COP) — no son botones que disparen una transaccion: bajo
// VIAN el pasajero nunca firma nada, la recarga la dispara el backend tras confirmar el pago
// (transferencia bancaria hoy, ver CLAUDE.md -> Backend).
export const TOP_UP_SUGGESTED_COP = [10_000, 20_000, 50_000];
