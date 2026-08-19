// Registro tarjeta (UID) -> wallet del pasajero. Es lo que consulta el validador (ESP32) cuando
// tiene cobertura de red — ver firmware/lib/via_core/via_card_reader_real.cpp::fetchWalletFromRegistry()
// y CARD_REGISTRY_URL en firmware/src/config.h. Si el validador no tiene red, cae al respaldo
// cacheado en la tarjeta (pendiente de hardware DESFire, ver firmware/SIMULATION.md) — este
// registro sigue siendo la fuente de verdad, la cache de la tarjeta nunca lo reemplaza.
import { Router } from "express";
import { loadJson, saveJson } from "./jsonStore.js";

const CARD_REGISTRY_FILE = process.env.CARD_REGISTRY_FILE ?? "./data/cards.json";
const ADMIN_SECRET = process.env.ADMIN_SECRET;

/** UID en hex compacto (sin separadores, p.ej. "04A2B3C1") -> direccion "0x...". */
type CardRegistry = Record<string, string>;

const cards: CardRegistry = loadJson(CARD_REGISTRY_FILE, {});

function normalizeUid(uid: string): string {
  return uid.toUpperCase();
}

export function getWallet(uidHex: string): string | undefined {
  return cards[normalizeUid(uidHex)];
}

export function registerCard(uidHex: string, wallet: string): void {
  cards[normalizeUid(uidHex)] = wallet;
  saveJson(CARD_REGISTRY_FILE, cards);
}

export const cardRegistryRouter = Router();

// GET /cards/:uid -> { wallet } | 404. Formato de respuesta acordado con el firmware: ver
// fetchWalletFromRegistry(), que busca literalmente `"wallet":"` en el cuerpo de la respuesta.
cardRegistryRouter.get("/cards/:uid", (req, res) => {
  const wallet = getWallet(req.params.uid);
  if (!wallet) {
    res.status(404).json({ error: "tarjeta no registrada" });
    return;
  }
  res.json({ wallet });
});

// POST /cards { uid, wallet } — registra una tarjeta nueva. Protegido por un secreto compartido
// simple (header X-Admin-Secret): alcanza para esta etapa; con un panel de administracion real,
// reemplazar por autenticacion propia.
cardRegistryRouter.post("/cards", (req, res) => {
  if (!ADMIN_SECRET || req.header("X-Admin-Secret") !== ADMIN_SECRET) {
    res.status(401).json({ error: "no autorizado" });
    return;
  }

  const { uid, wallet } = (req.body ?? {}) as { uid?: unknown; wallet?: unknown };
  if (typeof uid !== "string" || uid.length === 0 || typeof wallet !== "string" || !/^0x[0-9a-fA-F]{40}$/.test(wallet)) {
    res.status(400).json({ error: "payload invalido: se espera { uid: string, wallet: '0x...' }" });
    return;
  }

  registerCard(uid, wallet);
  res.json({ ok: true });
});
