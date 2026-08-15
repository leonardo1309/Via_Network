"use client";

import { useCallback, useEffect, useRef, useState } from "react";
import Image from "next/image";
import Link from "next/link";
import { encodeFunctionData, formatUnits, parseUnits } from "viem";
import {
  useAccount,
  useConnect,
  useReadContract,
  useReadContracts,
  usePublicClient,
} from "wagmi";
import {
  chain,
  operatorAddress,
  isConfigured,
  DEPLOY_BLOCK,
  LOGS_CHUNK_BLOCKS,
  FARES_LOOKBACK_BLOCKS,
  MINIPAY_FEE_CURRENCY,
  tariffLabel,
  zoneName,
} from "@/lib/config";
import { erc20Abi, operatorAbi } from "@/lib/abi";
import { isMiniPay, hasInjectedProvider, getWalletClient } from "@/lib/minipay";

type Fare = {
  txHash: string;
  amount: bigint;
  busId: bigint;
  zoneId: bigint;
  originZone: bigint;
  destinationZone: bigint;
  durationSeconds: bigint;
  timestamp: bigint;
};

// Montos de recarga en pesos. Se aprueba un monto concreto (nunca un allowance ilimitado, ver
// CLAUDE.md) y se expresa en plata, no en "pasajes": con tarifas de 1500 a 5000 segun el tramo, un
// contador de pasajes seria enganoso — dependeria de cual viaje haga el pasajero.
const TOP_UP_AMOUNTS_COP = [10_000, 20_000, 50_000];

const COP = new Intl.NumberFormat("es-CO");

/** Formatea un monto del token (18 decimales) como pesos, sin decimales. */
function formatCop(value: bigint, decimals: number): string {
  return COP.format(Math.round(Number(formatUnits(value, decimals))));
}

const TIME_FMT = new Intl.DateTimeFormat("es-CO", { hour: "2-digit", minute: "2-digit" });
const DAY_FMT = new Intl.DateTimeFormat("es-CO", { weekday: "long", day: "numeric", month: "long" });

/** Hora del cobro, a partir del timestamp (en segundos) del evento FarePaid. */
function formatTime(timestamp: bigint): string {
  return TIME_FMT.format(new Date(Number(timestamp) * 1000));
}

/** Duracion del viaje en formato corto: "45 s", "18 min", "1 h 5 min". */
function formatDuration(seconds: bigint): string {
  const total = Number(seconds);
  if (total < 60) return `${total} s`;

  const minutes = Math.round(total / 60);
  if (minutes < 60) return `${minutes} min`;

  const hours = Math.floor(minutes / 60);
  const rest = minutes % 60;
  return rest === 0 ? `${hours} h` : `${hours} h ${rest} min`;
}

/**
 * Agrupa los viajes por dia, conservando el orden (mas reciente primero) que traen.
 * Devuelve pares [etiqueta del dia, viajes de ese dia].
 */
function groupFaresByDay(fares: Fare[]): [string, Fare[]][] {
  const groups: [string, Fare[]][] = [];
  const today = new Date().toDateString();
  const yesterday = new Date(Date.now() - 86_400_000).toDateString();

  for (const fare of fares) {
    const date = new Date(Number(fare.timestamp) * 1000);
    const key = date.toDateString();
    const label = key === today ? "Hoy" : key === yesterday ? "Ayer" : DAY_FMT.format(date);

    const last = groups[groups.length - 1];
    if (last && last[0] === label) {
      last[1].push(fare);
    } else {
      groups.push([label, [fare]]);
    }
  }

  return groups;
}

export default function Home() {
  const { address, isConnected } = useAccount();
  const { connect, connectors, isPending: connectPending } = useConnect();
  const publicClient = usePublicClient();

  const [checkedWallet, setCheckedWallet] = useState(false);
  const [walletMissing, setWalletMissing] = useState(false);
  const [providerCheckAttempts, setProviderCheckAttempts] = useState(0);
  const [fares, setFares] = useState<Fare[]>([]);
  const [addressCopied, setAddressCopied] = useState(false);
  const [pendingAmount, setPendingAmount] = useState<number | null>(null);
  const [error, setError] = useState<string | null>(null);

  // --- Conexion: auto-connect dentro de MiniPay, boton explicito fuera de ella (zero-click connect). ---
  // Algunos wallets (MiniPay incluido) inyectan window.ethereum despues del primer render, no antes —
  // reintenta por ~4s en vez de decidir "sin wallet" en la primera revision.
  useEffect(() => {
    const MAX_ATTEMPTS = 20;
    if (hasInjectedProvider()) {
      if (isMiniPay()) {
        connect({ connector: connectors[0] });
      }
      // eslint-disable-next-line react-hooks/set-state-in-effect
      setCheckedWallet(true);
      return;
    }
    if (providerCheckAttempts >= MAX_ATTEMPTS) {
      setWalletMissing(true);
      setCheckedWallet(true);
      return;
    }
    const timer = setTimeout(() => setProviderCheckAttempts((n) => n + 1), 200);
    return () => clearTimeout(timer);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [providerCheckAttempts]);

  // --- Datos on-chain: token de pago, saldo, aprobacion, precio de zona (via wagmi). ---
  const { data: tokenAddress } = useReadContract({
    address: operatorAddress,
    abi: operatorAbi,
    functionName: "getPaymentToken",
  });

  const { data: tokenData, refetch: refetchTokenData } = useReadContracts({
    allowFailure: false,
    contracts:
      address && tokenAddress
        ? ([
            { address: tokenAddress, abi: erc20Abi, functionName: "symbol" },
            { address: tokenAddress, abi: erc20Abi, functionName: "decimals" },
            { address: tokenAddress, abi: erc20Abi, functionName: "balanceOf", args: [address] },
            {
              address: tokenAddress,
              abi: erc20Abi,
              functionName: "allowance",
              args: [address, operatorAddress],
            },
          ] as const)
        : [],
    // Un validador puede cobrar un pasaje en cualquier momento fuera de la app (tap en el bus) —
    // sin polling, el saldo/allowance quedarian obsoletos hasta que el usuario cierre y reabra.
    query: { enabled: Boolean(address && tokenAddress), refetchInterval: 3000 },
  });

  const [symbol, decimals, balance, allowance] = tokenData ?? [];

  // --- Historial: eventos FarePaid del pasajero conectado. ---
  // Acumulado por hash de transaccion, para poder consultar solo los bloques nuevos en cada sondeo
  // en vez de rebarrer todo el historial cada 3 segundos.
  const faresByHash = useRef<Map<string, Fare>>(new Map());
  const lastScannedBlock = useRef<bigint | null>(null);
  // Cuenta a la que pertenece el acumulado de arriba. Si cambia, ese historial ya no aplica.
  const cacheOwner = useRef<`0x${string}` | undefined>(undefined);

  const refreshFares = useCallback(async () => {
    if (!address || !publicClient) return;

    // El descarte va aqui y no en su propio efecto: asi la cache y su duena se invalidan de forma
    // atomica con la consulta que las repuebla, y no queda una ventana en la que se muestren los
    // viajes de la cuenta anterior.
    if (cacheOwner.current !== address) {
      faresByHash.current = new Map();
      lastScannedBlock.current = null;
      cacheOwner.current = address;
      setFares([]);
    }

    try {
      const head = await publicClient.getBlockNumber();

      // Primera carga: barrido acotado hacia atras. Despues: solo lo nuevo.
      let from: bigint;
      if (lastScannedBlock.current === null) {
        const floor = head > FARES_LOOKBACK_BLOCKS ? head - FARES_LOOKBACK_BLOCKS : 0n;
        from = floor > DEPLOY_BLOCK ? floor : DEPLOY_BLOCK;
      } else {
        from = lastScannedBlock.current + 1n;
      }
      if (from > head) return;

      // El RPC rechaza rangos grandes ("Invalid parameters"), asi que se trocea. Sin esto, la
      // consulta completa desde el deploy falla entera y el historial queda vacio en silencio.
      for (let start = from; start <= head; start += LOGS_CHUNK_BLOCKS) {
        const end = start + LOGS_CHUNK_BLOCKS - 1n > head ? head : start + LOGS_CHUNK_BLOCKS - 1n;
        const logs = await publicClient.getLogs({
          address: operatorAddress,
          event: operatorAbi[2],
          args: { user: address },
          fromBlock: start,
          toBlock: end,
        });
        for (const log of logs) {
          faresByHash.current.set(log.transactionHash, {
            txHash: log.transactionHash,
            amount: log.args.amount!,
            busId: log.args.busId!,
            zoneId: log.args.zoneId!,
            originZone: log.args.originZone!,
            destinationZone: log.args.destinationZone!,
            durationSeconds: log.args.durationSeconds!,
            timestamp: log.args.timestamp!,
          });
        }
      }

      lastScannedBlock.current = head;
      setFares(
        [...faresByHash.current.values()].sort((a, b) => Number(b.timestamp - a.timestamp)),
      );
    } catch {
      // Un fallo puntual del RPC no debe romper la pantalla: se reintenta en el proximo sondeo.
      // Antes esto se tragaba el error sin try/catch y el historial quedaba vacio sin explicacion.
    }
  }, [address, publicClient]);

  useEffect(() => {
    void refreshFares();

    // Igual que el saldo/allowance arriba: un cobro fuera de la app no dispara ningun re-render por
    // si solo, asi que hay que re-consultar los logs periodicamente para que el historial se actualice
    // sin que el usuario tenga que cerrar y volver a abrir la MiniApp.
    const interval = setInterval(() => void refreshFares(), 3000);
    return () => clearInterval(interval);
  }, [refreshFares]);

  // --- Recarga: aprueba un monto concreto en pesos (nunca un allowance ilimitado). ---
  async function topUp(cop: number) {
    if (!address || !tokenAddress || decimals === undefined) return;
    const wallet = getWalletClient();
    if (!wallet) return;

    setPendingAmount(cop);
    setError(null);
    try {
      // Se aprueba el monto pedido ADEMAS de lo que ya quedaba aprobado, que es lo que espera
      // alguien que "recarga": si no, recargar 10.000 sobre un saldo aprobado de 9.500 lo bajaria.
      const amount = parseUnits(String(cop), decimals) + (allowance ?? 0n);
      const data = encodeFunctionData({
        abi: erc20Abi,
        functionName: "approve",
        args: [operatorAddress, amount],
      });

      // La red fee siempre se paga en USDm, no en el token de pasajes (COPm) — ver MINIPAY_FEE_CURRENCY.
      await wallet.sendTransaction({
        account: address,
        to: tokenAddress,
        data,
        feeCurrency: MINIPAY_FEE_CURRENCY,
      });

      await Promise.all([refetchTokenData(), refreshFares()]);
    } catch {
      setError("La recarga no se pudo completar. Verifica que tengas saldo de USDm para la red fee.");
    } finally {
      setPendingAmount(null);
    }
  }

  // Lo que el validador puede cobrar sin que el pasajero vuelva a aprobar: el menor entre lo
  // aprobado y lo que realmente tiene. Mostrar solo el allowance seria enganoso si no hay saldo.
  const spendable =
    allowance !== undefined && balance !== undefined
      ? (allowance < balance ? allowance : balance)
      : undefined;

  if (!isConfigured()) {
    return (
      <div className="flex flex-1 items-center justify-center bg-zinc-50 p-6 dark:bg-black">
        <p className="max-w-sm text-center text-sm text-zinc-600 dark:text-zinc-400">
          Falta configuracion: copia <code>.env.local.example</code> a <code>.env.local</code> y
          completa <code>NEXT_PUBLIC_RPC_URL</code> y <code>NEXT_PUBLIC_OPERATOR_ADDRESS</code>.
        </p>
      </div>
    );
  }

  const initializing = !checkedWallet || connectPending;

  return (
    <div className="flex flex-col flex-1 items-center bg-zinc-50 font-sans dark:bg-black">
      <main className="flex flex-1 w-full max-w-sm flex-col gap-6 px-5 py-10">
        <header className="flex items-center gap-3">
          <Image
            src="/logo.png"
            alt="Via Network"
            width={36}
            height={36}
            className="h-9 w-9 shrink-0 rounded-full"
            priority
          />
          <div>
            <h1 className="text-lg font-semibold text-zinc-900 dark:text-zinc-50">VIA Pay</h1>
            <p className="text-xs text-zinc-500 dark:text-zinc-400">
              {chain.name} · Pasaje de transporte publico
            </p>
          </div>
        </header>

        {initializing && <p className="text-sm text-zinc-500">Conectando…</p>}

        {!initializing && walletMissing && (
          <p className="rounded-lg bg-zinc-100 p-4 text-sm text-zinc-700 dark:bg-zinc-900 dark:text-zinc-300">
            Abre esta pagina dentro de MiniPay para continuar.
          </p>
        )}

        {/* Boton manual solo fuera de MiniPay — nunca mostrar "Conectar" dentro de MiniPay (zero-click connect). */}
        {!initializing && !walletMissing && !isConnected && !isMiniPay() && (
          <button
            onClick={() => connect({ connector: connectors[0] })}
            className="rounded-full bg-zinc-900 px-5 py-3 text-sm font-medium text-white dark:bg-zinc-50 dark:text-zinc-900"
          >
            Conectar
          </button>
        )}

        {address && (
          <>
            <section className="rounded-xl bg-white p-5 shadow-sm dark:bg-zinc-900">
              <p className="text-xs uppercase tracking-wide text-zinc-500 dark:text-zinc-400">Saldo</p>
              <p className="mt-1 text-3xl font-semibold tabular-nums text-zinc-900 dark:text-zinc-50">
                {balance !== undefined && decimals !== undefined ? formatUnits(balance, decimals) : "—"}{" "}
                <span className="text-lg text-zinc-500 dark:text-zinc-400">{symbol}</span>
              </p>
              <button
                onClick={() => {
                  navigator.clipboard.writeText(address).then(() => {
                    setAddressCopied(true);
                    setTimeout(() => setAddressCopied(false), 2000);
                  });
                }}
                className="mt-3 text-xs text-zinc-400 underline decoration-dotted underline-offset-2"
              >
                {addressCopied
                  ? "Direccion copiada"
                  : `Cuenta: ${address.slice(0, 6)}…${address.slice(-4)} (toca para copiar)`}
              </button>
            </section>

            <section className="rounded-xl bg-white p-5 shadow-sm dark:bg-zinc-900">
              <p className="text-xs uppercase tracking-wide text-zinc-500 dark:text-zinc-400">
                Disponible para viajar
              </p>
              <p className="mt-1 text-2xl font-semibold tabular-nums text-zinc-900 dark:text-zinc-50">
                {spendable !== undefined && decimals !== undefined
                  ? `$${formatCop(spendable, decimals)}`
                  : "—"}
              </p>
              {spendable !== undefined &&
                allowance !== undefined &&
                balance !== undefined &&
                decimals !== undefined &&
                allowance < balance && (
                  <p className="mt-1 text-xs text-zinc-400">
                    Tenes ${formatCop(balance, decimals)} de saldo; este es el limite que autorizaste.
                  </p>
                )}
              <div className="mt-4 flex gap-2">
                {TOP_UP_AMOUNTS_COP.map((cop) => (
                  <button
                    key={cop}
                    onClick={() => topUp(cop)}
                    disabled={pendingAmount !== null}
                    className="flex-1 rounded-lg bg-lime-400 py-2 text-sm font-medium text-zinc-900 disabled:opacity-50 dark:bg-lime-500"
                  >
                    {pendingAmount === cop ? "…" : `+$${COP.format(cop)}`}
                  </button>
                ))}
              </div>
              {error && <p className="mt-2 text-xs text-red-600">{error}</p>}
            </section>

            <section className="rounded-xl bg-white p-5 shadow-sm dark:bg-zinc-900">
              <p className="text-xs uppercase tracking-wide text-zinc-500 dark:text-zinc-400">
                Viajes recientes
              </p>
              {fares.length === 0 && (
                <p className="mt-2 text-sm text-zinc-400">Aun no hay viajes registrados.</p>
              )}
              {groupFaresByDay(fares.slice(0, 30)).map(([day, dayFares]) => (
                <div key={day} className="mt-4 first:mt-2">
                  <p className="text-xs font-medium capitalize text-zinc-400">{day}</p>
                  <ul className="mt-1 divide-y divide-zinc-100 dark:divide-zinc-800">
                    {dayFares.map((fare) => (
                      <li key={fare.txHash} className="flex items-baseline justify-between gap-3 py-2">
                        <span className="min-w-0">
                          <span className="block truncate text-sm text-zinc-800 dark:text-zinc-100">
                            {zoneName(fare.originZone)} → {zoneName(fare.destinationZone)}
                          </span>
                          <span className="mt-0.5 block text-xs text-zinc-400">
                            {formatTime(fare.timestamp)} · {formatDuration(fare.durationSeconds)} ·{" "}
                            {tariffLabel(fare.zoneId)} · Bus {fare.busId.toString()}
                          </span>
                        </span>
                        <span className="shrink-0 tabular-nums text-sm font-medium text-zinc-900 dark:text-zinc-50">
                          {decimals !== undefined
                            ? `-$${formatCop(fare.amount, decimals)}`
                            : fare.amount.toString()}
                        </span>
                      </li>
                    ))}
                  </ul>
                </div>
              ))}
            </section>
          </>
        )}

        <footer className="mt-auto flex flex-col items-center gap-2 pt-6 text-center text-xs text-zinc-400">
          <p>Via Network · Operado por Via Network SAS</p>
          <nav className="flex gap-3 underline-offset-2">
            <a href="https://t.me/Le0_130" target="_blank" rel="noopener noreferrer" className="hover:underline">
              Soporte
            </a>
            <Link href="/tos" className="hover:underline">
              Terminos
            </Link>
            <Link href="/privacy" className="hover:underline">
              Privacidad
            </Link>
          </nav>
        </footer>
      </main>
    </div>
  );
}
