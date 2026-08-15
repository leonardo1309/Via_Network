export const operatorAbi = [
  {
    type: "function",
    name: "collectFareWithSig",
    stateMutability: "nonpayable",
    inputs: [
      { name: "_user", type: "address" },
      { name: "_busId", type: "uint256" },
      { name: "_zoneId", type: "uint256" },
      // Zonas de origen/destino y duracion: viajan en el recibo (evento FarePaid) para que la
      // MiniApp pueda mostrar el trayecto. Van firmadas dentro del mensaje EIP-712, asi que el
      // relayer no puede alterarlas.
      { name: "_originZone", type: "uint256" },
      { name: "_destinationZone", type: "uint256" },
      { name: "_durationSeconds", type: "uint256" },
      { name: "_nonce", type: "uint256" },
      { name: "_signature", type: "bytes" },
    ],
    outputs: [],
  },
  {
    type: "function",
    name: "getNonce",
    stateMutability: "view",
    inputs: [{ name: "_validator", type: "address" }],
    outputs: [{ name: "", type: "uint256" }],
  },
] as const;
