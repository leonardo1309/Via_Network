"use client";

import { useCallback, useEffect, useRef, useState } from "react";
import Image from "next/image";
import Link from "next/link";
import { formatUnits } from "viem";
import { useAccount, useConnect, useReadContract, useReadContracts, usePublicClient } from "wagmi";
import {
  chain,
  operatorAddress,
  isConfigured,
  DEPLOY_BLOCK,
  LOGS_CHUNK_BLOCKS,
  FARES_LOOKBACK_BLOCKS,
  VIAN_DECIMALS,
  TOP_UP_SUGGESTED_COP,
  tariffLabel,
  zoneName,
} from "@/lib/config";
import { vianAbi, operatorAbi, farePaidEvent } from "@/lib/abi";
import { isMiniPay, hasInjectedProvider } from "@/lib/minipay";

const SUPPORT_URL = "https://t.me/Le0_130";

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

const COP = new Intl.NumberFormat("es-CO");

/** Formatea un monto de VIAN (18 decimales, 1 VIAN = 1 COP) como pesos, sin decimales. */
function formatCop(value: bigint): string {
  return COP.format(Math.round(Number(formatUnits(value, VIAN_DECIMALS))));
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

  // --- Datos on-chain: direccion de VIAN, saldo, deuda pendiente (via wagmi). ---
  const { data: vianAddress } = useReadContract({
    address: operatorAddress,
    abi: operatorAbi,
    functionName: "getVianToken",
  });

  const { data: accountData } = useReadContracts({
    allowFailure: false,
    contracts:
      address && vianAddress
        ? ([
            { address: vianAddress, abi: vianAbi, functionName: "balanceOf", args: [address] },
            { address: operatorAddress, abi: operatorAbi, functionName: "getDebt", args: [address] },
          ] as const)
        : [],
    // Un validador puede cobrar un pasaje en cualquier momento fuera de la app (tap en el bus) —
    // sin polling, el saldo/deuda quedarian obsoletos hasta que el usuario cierre y reabra.
    query: { enabled: Boolean(address && vianAddress), refetchInterval: 3000 },
  });

  const [balance, debt] = accountData ?? [];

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
          event: farePaidEvent,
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
    }
  }, [address, publicClient]);

  useEffect(() => {
    void refreshFares();

    // Igual que el saldo/deuda arriba: un cobro fuera de la app no dispara ningun re-render por si
    // solo, asi que hay que re-consultar los logs periodicamente para que el historial se actualice
    // sin que el usuario tenga que cerrar y volver a abrir la MiniApp.
    const interval = setInterval(() => void refreshFares(), 3000);
    return () => clearInterval(interval);
  }, [refreshFares]);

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
  const hasDebt = debt !== undefined && debt > 0n;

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
            {/* Debt y balance nunca son positivos a la vez (VIA_Operator quema todo el saldo antes de
                generar deuda), asi que es un solo numero: negativo y en alarma si hay deuda pendiente,
                normal si no. */}
            <section
              className={
                hasDebt
                  ? "rounded-xl border border-amber-300 bg-amber-50 p-5 dark:border-amber-800 dark:bg-amber-950"
                  : "rounded-xl bg-white p-5 shadow-sm dark:bg-zinc-900"
              }
            >
              <p
                className={
                  hasDebt
                    ? "text-xs uppercase tracking-wide text-amber-700 dark:text-amber-400"
                    : "text-xs uppercase tracking-wide text-zinc-500 dark:text-zinc-400"
                }
              >
                Saldo
              </p>
              <p
                className={
                  hasDebt
                    ? "mt-1 text-3xl font-semibold tabular-nums text-amber-900 dark:text-amber-200"
                    : "mt-1 text-3xl font-semibold tabular-nums text-zinc-900 dark:text-zinc-50"
                }
              >
                {hasDebt
                  ? `-$${formatCop(debt!)}`
                  : balance !== undefined
                    ? `$${formatCop(balance)}`
                    : "—"}
              </p>
              {hasDebt && (
                <p className="mt-1 text-xs text-amber-700 dark:text-amber-400">
                  Tu ultimo viaje supero el saldo disponible. Recarga para poder abordar un nuevo bus.
                </p>
              )}
              <button
                onClick={() => {
                  navigator.clipboard.writeText(address).then(() => {
                    setAddressCopied(true);
                    setTimeout(() => setAddressCopied(false), 2000);
                  });
                }}
                className={
                  hasDebt
                    ? "mt-3 text-xs text-amber-600 underline decoration-dotted underline-offset-2 dark:text-amber-500"
                    : "mt-3 text-xs text-zinc-400 underline decoration-dotted underline-offset-2"
                }
              >
                {addressCopied
                  ? "Direccion copiada"
                  : `Cuenta: ${address.slice(0, 6)}…${address.slice(-4)} (toca para copiar)`}
              </button>
            </section>

            <section className="rounded-xl bg-white p-5 shadow-sm dark:bg-zinc-900">
              <p className="text-xs uppercase tracking-wide text-zinc-500 dark:text-zinc-400">
                Como recargar
              </p>
              <p className="mt-2 text-sm text-zinc-600 dark:text-zinc-300">
                Por ahora la recarga es manual: haz una transferencia y avisanos por soporte para que
                se refleje en tu saldo.
              </p>
              <div className="mt-4 flex gap-2">
                {TOP_UP_SUGGESTED_COP.map((cop) => (
                  <span
                    key={cop}
                    className="flex-1 rounded-lg bg-zinc-100 py-2 text-center text-sm font-medium text-zinc-700 dark:bg-zinc-800 dark:text-zinc-200"
                  >
                    ${COP.format(cop)}
                  </span>
                ))}
              </div>
              <a
                href={SUPPORT_URL}
                target="_blank"
                rel="noopener noreferrer"
                className="mt-4 block rounded-lg bg-lime-400 py-2 text-center text-sm font-medium text-zinc-900 dark:bg-lime-500"
              >
                Contactar soporte para recargar
              </a>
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
                          -${formatCop(fare.amount)}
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
            <a href={SUPPORT_URL} target="_blank" rel="noopener noreferrer" className="hover:underline">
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
