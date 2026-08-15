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

// USDm — usado como feeCurrency (paga la red fee), NO como token de pasajes (ese es COPm, ver
// VIA_Operator.getPaymentToken). Confirmado en dispositivo real: MiniPay solo procesa fee abstraction
// para su lista "bendecida" de tokens (USDm/USDC/USDT) — pasarle COPm como feeCurrency silenciosamente
// cae a exigir CELO nativo (que MiniPay oculta y el pasajero no tiene), aunque COPm si sea un fee
// currency valido a nivel de protocolo Celo (registrado en FeeCurrencyDirectory). El pasajero necesita
// entonces un poco de USDm ademas de su saldo de COPm, solo para cubrir la red fee.
export const MINIPAY_FEE_CURRENCY =
  process.env.NEXT_PUBLIC_CHAIN === "mainnet"
    ? "0x765DE816845861e75A25fCA122bb6898B8B1282a"
    : "0xdE9e4C3ce781b4bA68120d6261cbad65ce0aB00b";
