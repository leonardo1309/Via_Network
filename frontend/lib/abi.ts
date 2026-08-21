// VIAN es un ERC20 estandar de solo lectura para el pasajero (mint/burn son onlyRole, ver
// src/VIAN.sol) — balanceOf es lo unico que la MiniApp necesita leer de el.
export const vianAbi = [
  {
    type: "function",
    name: "balanceOf",
    stateMutability: "view",
    inputs: [{ name: "account", type: "address" }],
    outputs: [{ name: "", type: "uint256" }],
  },
] as const;

// Export nombrado separado (no un indice dentro de operatorAbi) para que publicClient.getLogs()
// reciba el tipo exacto de AbiEvent sin depender de la posicion del item en el array — mismo patron
// que backend/src/abi.ts.
export const farePaidEvent = {
  type: "event",
  name: "FarePaid",
  inputs: [
    { name: "user", type: "address", indexed: true },
    { name: "amount", type: "uint256", indexed: false },
    { name: "busId", type: "uint256", indexed: true },
    { name: "zoneId", type: "uint256", indexed: true },
    // originZone/destinationZone son LUGARES del corredor; zoneId es la TARIFA que resulta de ese
    // par. Con los tres se puede mostrar "Chia -> Tabio" en vez de solo "2 bandas".
    { name: "originZone", type: "uint256", indexed: false },
    { name: "destinationZone", type: "uint256", indexed: false },
    { name: "durationSeconds", type: "uint256", indexed: false },
    { name: "timestamp", type: "uint256", indexed: false },
  ],
} as const;

// Fragmento de VIA_Operator relevante para el pasajero (no incluye collectFare/collectFareWithSig
// ni recharge, esas las llaman el validador/backend — ver firmware/ y backend/).
export const operatorAbi = [
  {
    type: "function",
    name: "getVianToken",
    stateMutability: "view",
    inputs: [],
    outputs: [{ name: "", type: "address" }],
  },
  {
    type: "function",
    name: "getDebt",
    stateMutability: "view",
    inputs: [{ name: "_user", type: "address" }],
    outputs: [{ name: "", type: "uint256" }],
  },
  {
    type: "function",
    name: "getZonePrice",
    stateMutability: "view",
    inputs: [{ name: "_zoneId", type: "uint256" }],
    outputs: [{ name: "", type: "uint256" }],
  },
  farePaidEvent,
] as const;
