// Fragmento de VIA_Operator relevante para el backend: recargar saldo (mint via recharge, que paga
// deuda primero), y leer los eventos que alimentan la liquidacion diaria. Deliberadamente excluye
// collectFare*/collectFareWithSig — esos los firma el validador (ver firmware/ y relayer/).
export const operatorAbi = [
  {
    type: "function",
    name: "recharge",
    stateMutability: "nonpayable",
    inputs: [
      { name: "_user", type: "address" },
      { name: "_copAmount", type: "uint256" },
      { name: "_paymentRef", type: "bytes32" },
    ],
    outputs: [],
  },
  {
    type: "function",
    name: "getBusOperator",
    stateMutability: "view",
    inputs: [{ name: "_busId", type: "uint256" }],
    outputs: [{ name: "", type: "uint256" }],
  },
  {
    type: "function",
    name: "getDebt",
    stateMutability: "view",
    inputs: [{ name: "_user", type: "address" }],
    outputs: [{ name: "", type: "uint256" }],
  },
  {
    type: "event",
    name: "FarePaid",
    inputs: [
      { name: "user", type: "address", indexed: true },
      { name: "amount", type: "uint256", indexed: false },
      { name: "busId", type: "uint256", indexed: true },
      { name: "zoneId", type: "uint256", indexed: true },
      { name: "originZone", type: "uint256", indexed: false },
      { name: "destinationZone", type: "uint256", indexed: false },
      { name: "durationSeconds", type: "uint256", indexed: false },
      { name: "timestamp", type: "uint256", indexed: false },
    ],
  },
  {
    type: "event",
    name: "FareLoanIssued",
    inputs: [
      { name: "user", type: "address", indexed: true },
      { name: "busId", type: "uint256", indexed: true },
      { name: "amount", type: "uint256", indexed: false },
      { name: "timestamp", type: "uint256", indexed: false },
    ],
  },
] as const;

// Referencias directas por nombre, para publicClient.getLogs({ event: ... }) en settlement.ts —
// mas seguro que indexar operatorAbi por posicion, que se rompe en silencio si el arreglo cambia.
export const farePaidEvent = operatorAbi.find((item) => item.type === "event" && item.name === "FarePaid")!;
export const fareLoanIssuedEvent = operatorAbi.find(
  (item) => item.type === "event" && item.name === "FareLoanIssued"
)!;
