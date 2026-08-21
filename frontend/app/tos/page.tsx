import Link from "next/link";

export const metadata = {
  title: "Terminos de Servicio - VIA Pay",
};

export default function TermsOfService() {
  return (
    <div className="mx-auto flex w-full max-w-sm flex-1 flex-col gap-4 px-5 py-10 text-sm text-zinc-700 dark:text-zinc-300">
      <Link href="/" className="text-xs text-zinc-400 hover:underline">
        &larr; Volver
      </Link>
      <h1 className="text-lg font-semibold text-zinc-900 dark:text-zinc-50">
        Terminos de Servicio
      </h1>
      <p className="text-xs text-zinc-400">Ultima actualizacion: borrador inicial, pendiente de revision legal.</p>

      <p>
        VIA Pay es operada por Via Network SAS (&quot;Via Network&quot;, &quot;nosotros&quot;). Al usar esta MiniApp
        dentro de MiniPay aceptas estos terminos.
      </p>

      <h2 className="font-semibold text-zinc-900 dark:text-zinc-50">1. Que hace VIA Pay</h2>
      <p>
        VIA Pay te muestra tu saldo en VIAN, el vale de pasaje propio de Via Network (1 VIAN = 1
        COP, no es una stablecoin ni es transferible a otra billetera). Un validador fisico
        instalado en un bus autorizado descuenta el valor de tu pasaje de ese saldo a traves del
        contrato inteligente `VIA_Operator` en la red Celo. Tu nunca firmas ni autorizas el cobro
        desde la app: el validador lo hace directamente al bajar del bus.
      </p>

      <h2 className="font-semibold text-zinc-900 dark:text-zinc-50">2. Recargas y prestamo de pasaje</h2>
      <p>
        VIAN se recarga fuera de la app: haces una transferencia y, una vez confirmado el pago,
        Via mintea el VIAN correspondiente a tu billetera. Si un cobro supera tu saldo disponible,
        el contrato te presta ese pasaje como deuda y bloquea un nuevo abordaje hasta que recargues
        y la deuda quede saldada; nunca te deja varado a mitad de un viaje ya iniciado.
      </p>

      <h2 className="font-semibold text-zinc-900 dark:text-zinc-50">3. Tu responsabilidad</h2>
      <p>
        Eres responsable de la custodia de tu billetera. Via Network no puede transferir tu VIAN a
        ninguna otra direccion ni fuera de este circuito cerrado: solo puede acreditarlo (recarga)
        o descontarlo por un pasaje realmente abordado (cobro con validacion GPS del validador).
      </p>

      <h2 className="font-semibold text-zinc-900 dark:text-zinc-50">4. Sin garantias</h2>
      <p>
        El servicio se ofrece &quot;tal cual&quot;, en fase de pruebas sobre Celo Sepolia y en desarrollo
        activo. Puede haber interrupciones o cambios sin previo aviso mientras el proyecto
        madura.
      </p>

      <h2 className="font-semibold text-zinc-900 dark:text-zinc-50">5. Contacto</h2>
      <p>
        Preguntas o incidencias: contactanos por el enlace de soporte en la pantalla principal.
      </p>
    </div>
  );
}
