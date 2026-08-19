// Datos de cada cooperativa de transporte (operatorId -> nombre, cuenta bancaria, comision).
//
// Deliberadamente FUERA de cadena: el id opaco (busId -> operatorId) si vive on-chain
// (VIA_Operator.getBusOperator, ver src/VIA_Operator.sol), pero una cuenta bancaria en un ledger
// publico e inmutable seria exponer para siempre el dato de un tercero — mismo criterio ya
// aplicado a las coordenadas GPS de los pasajeros.
import { loadJson, saveJson } from "./jsonStore.js";

const OPERATORS_FILE = process.env.OPERATORS_FILE ?? "./data/operators.json";

export interface OperatorInfo {
  nombre: string;
  /** Pendiente: la integracion bancaria real (Bre-B / transferencia) todavia no existe — ver
   * settlement.ts. Este campo queda listo para cuando exista. */
  cuentaBancaria?: string;
  /** Comision de Via sobre lo liquidado, en basis points. 0 hasta que se defina el modelo de ingresos. */
  comisionBps: number;
}

type OperatorsFile = Record<string, OperatorInfo>;

const operators: OperatorsFile = loadJson(OPERATORS_FILE, {});

export function getOperatorInfo(operatorId: number): OperatorInfo | undefined {
  return operators[String(operatorId)];
}

export function setOperatorInfo(operatorId: number, info: OperatorInfo): void {
  operators[String(operatorId)] = info;
  saveJson(OPERATORS_FILE, operators);
}

export function listOperators(): OperatorsFile {
  return operators;
}
