// Persistencia minima en archivo JSON, compartida por cardRegistry/recharge/operators.
//
// Placeholder deliberado: un archivo local no soporta escrituras concurrentes de verdad ni
// replica entre instancias. Sirve para esta etapa (validar la logica end-to-end); antes de manejar
// dinero o tarjetas de pasajeros reales en produccion, esto debe reemplazarse por una base de
// datos real.
import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { dirname } from "node:path";

export function loadJson<T>(filePath: string, fallback: T): T {
  if (!existsSync(filePath)) {
    return fallback;
  }
  return JSON.parse(readFileSync(filePath, "utf-8")) as T;
}

export function saveJson(filePath: string, data: unknown): void {
  mkdirSync(dirname(filePath), { recursive: true });
  writeFileSync(filePath, JSON.stringify(data, null, 2));
}
