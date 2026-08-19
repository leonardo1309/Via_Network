import "dotenv/config";
import express from "express";
import { account, feeCurrencyAddress, operatorAddress } from "./chain.js";
import { cardRegistryRouter } from "./cardRegistry.js";
import { manualRechargeRouter } from "./manualRecharge.js";
import { rechargeRouter } from "./recharge.js";
import { computeSettlement } from "./settlement.js";

const app = express();

// Captura el cuerpo crudo (rawBody) ademas de parsearlo: el webhook de recarga necesita los bytes
// exactos para verificar la firma HMAC — un JSON re-serializado no es necesariamente byte-a-byte
// identico al que envio la pasarela (orden de claves, espacios).
app.use(
  express.json({
    verify: (req, _res, buf) => {
      (req as unknown as { rawBody: Buffer }).rawBody = Buffer.from(buf);
    },
  })
);

app.get("/health", (_req, res) => {
  res.json({ ok: true });
});

app.use(cardRegistryRouter);
app.use(rechargeRouter);
app.use(manualRechargeRouter);

// GET /settlements/:date (YYYY-MM-DD) -> agregado por cooperativa, calculado desde los eventos
// on-chain. Solo el calculo — la transferencia bancaria real no esta conectada (ver settlement.ts).
app.get("/settlements/:date", async (req, res) => {
  try {
    const settlement = await computeSettlement(req.params.date);
    res.json({
      ...settlement,
      fromBlock: settlement.fromBlock.toString(),
      toBlock: settlement.toBlock.toString(),
    });
  } catch (err) {
    res.status(400).json({ error: (err as Error).message });
  }
});

const port = Number(process.env.PORT ?? 3002);
app.listen(port, () => {
  console.log(`Backend VIA Network escuchando en :${port}`);
  console.log(`Cuenta recharger (paga gas en ${feeCurrencyAddress}): ${account.address}`);
  console.log(`VIA_Operator: ${operatorAddress}`);
});
