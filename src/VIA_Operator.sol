// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import {AccessControl} from "@openzeppelin/contracts/access/AccessControl.sol";
import {EIP712} from "@openzeppelin/contracts/utils/cryptography/EIP712.sol";
import {ECDSA} from "@openzeppelin/contracts/utils/cryptography/ECDSA.sol";
import {VIAN} from "./VIAN.sol";

/*//////////////////////////////////////////////////////////////////////
                                 ERRORS
//////////////////////////////////////////////////////////////////////*/
error VIA_Operator__ZonaNoConfigurada();
error VIA_Operator__FirmanteNoAutorizado();
error VIA_Operator__NonceInvalido();
error VIA_Operator__DeudaPendiente();
error VIA_Operator__PagoYaProcesado();
error VIA_Operator__TopeDiarioExcedido();
error VIA_Operator__DescuentoInvalido();

/**
 * @title VIA_Operator
 * @author Via Network
 * @notice Cobra pasajes de transporte publico quemando VIAN, el vale de servicio propio de Via
 * Network, de la wallet del pasajero. Tambien procesa recargas (mint) cuando se confirma un pago
 * en pesos por un riel tradicional (ver backend/), y mantiene el registro de que cooperativa
 * opera cada bus para la liquidacion diaria fuera de cadena.
 * @dev El pasajero nunca firma una transaccion: ni el cobro (lo dispara el validador o un relayer
 * en su nombre) ni la recarga (la dispara el backend al confirmarse el pago). VIAN es intransferible
 * y solo este contrato puede mintearlo/quemarlo — ver VIAN.sol.
 */
contract VIA_Operator is AccessControl, EIP712 {
    /*//////////////////////////////////////////////////////////////////////
                               TYPE DECLARATIONS
    //////////////////////////////////////////////////////////////////////*/
    /// @notice Categoria tarifaria de un pasajero, para descuentos (estudiante, adulto mayor, etc.).
    /// @dev Placeholder deliberado: hoy nada asigna una categoria distinta de REGULAR ni un
    /// descuento distinto de cero (ver s_fareCategory/s_categoryDiscountBps), asi que el
    /// comportamiento actual no cambia en absoluto. Queda aplicado en `_collectFare` para que
    /// activarlo mas adelante sea solo llamar setFareCategory/setCategoryDiscount — sin volver a
    /// tocar la logica de cobro ni redisenar el evento FarePaid. Elegimos esto en vez de un
    /// estandar de token separado (ERC-1155): el descuento es una regla de PRECIO segun quien
    /// viaja, no una moneda distinta — ver el hilo de diseño para el razonamiento completo.
    /// @dev Solo agregar categorias al FINAL de esta lista — Solidity guarda el enum como su indice
    /// numerico, asi que insertar o reordenar valores existentes correrio los ids ya asignados.
    enum FareCategory {
        REGULAR,
        ESTUDIANTE,
        ADULTO_MAYOR
    }

    /*//////////////////////////////////////////////////////////////////////
                               STATE VARIABLES
    //////////////////////////////////////////////////////////////////////*/
    bytes32 public constant VALIDATOR_ROLE = keccak256("VALIDATOR_ROLE");

    /// @dev Backend que confirma pagos en pesos y dispara la recarga (mint) correspondiente.
    bytes32 public constant RECHARGER_ROLE = keccak256("RECHARGER_ROLE");

    /// @dev Tope de pasajes por dia para un mismo validador (no por busId, ver `_collectFare`).
    /// Acota el dano de una llave de validador comprometida: un bus real no mueve mas de esto
    /// en un dia, asi que ni siquiera una llave robada puede drenar sin limite mientras se detecta.
    uint256 public constant MAX_DAILY_FARES_PER_VALIDATOR = 200;

    /// @dev A partir de cuantos pasajes en un dia una misma wallet dispara `HighFrequencyUsage`.
    /// No bloquea el abordaje: a diferencia de un validador comprometido, cada viaje detras de esto
    /// es real (el bus lo llevo, el GPS lo valido) — el daño es reventa informal de la tarifa, no
    /// fraude contra el ledger, asi que la respuesta es señalizar para revision, no varar a alguien
    /// a mitad de un viaje legitimo (p.ej. una familia compartiendo una sola tarjeta). El numero
    /// queda muy por encima de cualquier uso familiar real y muy por debajo de lo que necesitaria
    /// un revendedor para que el negocio le rinda.
    uint256 public constant RESALE_ALERT_THRESHOLD = 20;

    /// @dev keccak256 del tipo EIP-712 de un cobro. No cambia con el modelo VIAN: la firma sigue
    /// certificando "este viaje ocurrio", nunca que token o monto se mueve como consecuencia. Si
    /// cambian los campos de collectFare hay que cambiar esta cadena tambien.
    bytes32 private constant COLLECT_FARE_TYPEHASH = keccak256(
        "CollectFare(address user,uint256 busId,uint256 zoneId,uint256 originZone,uint256 destinationZone,uint256 durationSeconds,uint256 nonce)"
    );

    /// @dev VIAN, el vale de servicio propio de Via Network. Este contrato tiene MINTER_ROLE y
    /// BURNER_ROLE sobre el (otorgados en el deploy, ver script/Deploy.s.sol).
    VIAN private immutable i_vian;

    /// @dev Precio por zona tarifaria, en la unidad minima de VIAN (18 decimales; 1 VIAN = 1 COP).
    /// @dev "Zona" aqui es una TARIFA (cuantas bandas recorrio el pasajero), no un lugar: el
    /// validador determina el lugar por GPS y de ahi deriva este id. Ver firmware/lib/via_core/via_fare.h.
    mapping(uint256 zoneId => uint256 price) private s_zonePrices;

    /// @dev nonce por validador, para que un relayer no pueda reenviar (replay) la misma firma.
    mapping(address validator => uint256 nonce) private s_nonces;

    /// @dev Cooperativa de transporte dueña de cada bus, para la liquidacion diaria fuera de
    /// cadena (ver backend/settlement.ts). Un id opaco: los datos bancarios de la cooperativa NO
    /// van on-chain, el mismo criterio ya aplicado a las coordenadas GPS de los pasajeros.
    mapping(uint256 busId => uint256 operatorId) private s_busOperator;

    /// @dev Deuda pendiente de un pasajero por un pasaje que su saldo no alcanzo a cubrir del
    /// todo (el "prestamo de un pasaje" de TuLlave/ConectaSabana). Nunca hay mas de un prestamo
    /// vivo por pasajero: mientras esto sea > 0, `_collectFare` rechaza un nuevo prestamo.
    mapping(address user => uint256 amount) private s_debt;

    /// @dev Referencias de pago ya procesadas, para que un webhook reintentado (o reenviado por
    /// alguien que lo intercepto) no mintee dos veces la misma recarga.
    mapping(bytes32 paymentRef => bool processed) private s_processedPayments;

    /// @dev Cuenta de pasajes por validador y por dia (`block.timestamp / 1 days`), para el tope
    /// de MAX_DAILY_FARES_PER_VALIDATOR.
    mapping(address validator => mapping(uint256 day => uint256 count)) private s_dailyFareCount;

    /// @dev Cuenta de pasajes por PASAJERO y por dia, para `RESALE_ALERT_THRESHOLD`. Separada de
    /// `s_dailyFareCount` a proposito: esa cuenta por validador (protege contra una llave
    /// comprometida), esta cuenta por wallet de pasajero (senala reventa informal).
    mapping(address user => mapping(uint256 day => uint256 count)) private s_userDailyFareCount;

    /// @dev Categoria tarifaria de cada pasajero. REGULAR (0, el default de Solidity) para
    /// cualquier wallet que nunca se haya tocado — asignarla es DEFAULT_ADMIN_ROLE, y hoy nada la
    /// llama: falta el proceso real de verificacion de elegibilidad (fuera de este contrato).
    mapping(address user => FareCategory category) private s_fareCategory;

    /// @dev Descuento de cada categoria sobre s_zonePrices, en basis points (10_000 = 100%). Las
    /// tres categorias empiezan en 0 (sin descuento) — mismo motivo que s_fareCategory arriba.
    mapping(FareCategory category => uint256 discountBps) private s_categoryDiscountBps;

    /*//////////////////////////////////////////////////////////////////////
                                    EVENTS
    //////////////////////////////////////////////////////////////////////*/
    /**
     * @notice Se emite en cada cobro, al bajarse el pasajero. `amount` es la tarifa completa del
     * viaje, sin importar si una parte quedo como prestamo (ver `FareLoanIssued`) — la cooperativa
     * se liquida por esto, no por lo efectivamente quemado.
     * @dev `originZone`/`destinationZone` son LUGARES del corredor y permiten reconstruir el
     * trayecto ("Chia -> Tabio") en la app del pasajero; `zoneId` es la TARIFA que resulta de ese
     * par. Se emiten los tres porque el precio se resuelve por tarifa, pero el recibo se lee por
     * trayecto.
     * @dev `durationSeconds` solo puede venir del validador: el tap-in nunca llega a la cadena (la
     * unica transaccion del viaje es este cobro, al bajar), asi que si no se registra aqui el dato
     * se pierde y no hay forma de reconstruirlo despues.
     * @dev Deliberadamente NO se emiten coordenadas. Publicar la ubicacion precisa de una persona
     * en un ledger inmutable y atada a su wallet seria un problema de privacidad; la zona es lo
     * bastante gruesa para no serlo.
     */
    event FarePaid(
        address indexed user,
        uint256 amount,
        uint256 indexed busId,
        uint256 indexed zoneId,
        uint256 originZone,
        uint256 destinationZone,
        uint256 durationSeconds,
        uint256 timestamp
    );
    /// @notice Se emite cuando el saldo del pasajero no alcanzo para el pasaje completo y el
    /// resto quedo como deuda ("prestamo de un pasaje"). `amount` es lo que quedo sin cobrar, no
    /// la tarifa completa (esa esta en el `FarePaid` de la misma transaccion).
    event FareLoanIssued(address indexed user, uint256 indexed busId, uint256 amount, uint256 timestamp);
    /// @notice Se emite en cada recarga confirmada. `debtRepaid` es lo que se descuenta primero de
    /// una deuda pendiente; `netMinted` es lo que efectivamente se mintea a la wallet del pasajero
    /// despues de saldar esa deuda.
    event Recharged(
        address indexed user,
        uint256 copAmount,
        uint256 debtRepaid,
        uint256 netMinted,
        bytes32 indexed paymentRef,
        uint256 timestamp
    );
    event BusOperatorUpdated(uint256 indexed busId, uint256 indexed operatorId);
    event ValidatorDeactivated(address indexed busAddress, uint256 timestamp);
    /// @notice Se emite UNA vez, al cruzar RESALE_ALERT_THRESHOLD pasajes en un mismo dia para una
    /// misma wallet. No bloquea nada — es una señal para revision manual (ver comentario del
    /// umbral), no un rechazo automatico.
    event HighFrequencyUsage(address indexed user, uint256 count, uint256 day);
    event FareCategoryUpdated(address indexed user, FareCategory category);
    event CategoryDiscountUpdated(FareCategory indexed category, uint256 discountBps);

    /*//////////////////////////////////////////////////////////////////////
                                  FUNCTIONS
    //////////////////////////////////////////////////////////////////////*/

    /// @notice Despliega el operador de cobro de pasajes.
    /// @param _vian Direccion de VIAN (ver script/Deploy.s.sol para el orden de deploy y roles).
    constructor(address _vian) EIP712("VIA_Operator", "1") {
        _grantRole(DEFAULT_ADMIN_ROLE, msg.sender);
        i_vian = VIAN(_vian);

        // Precios en la unidad minima de VIAN (18 decimales; 1 VIAN = 1 COP, sin factor de
        // conversion) — sin el 1e18 estos numeros serian practicamente cero.
        //
        // La tarifa depende de cuantas "bandas" recorrio el pasajero entre el tap-in y el tap-out,
        // siendo una banda el salto entre dos zonas consecutivas del corredor. Estos precios DEBEN
        // coincidir con la tabla de firmware/lib/via_core/via_fare.cpp, que es la que le muestra al
        // pasajero cuanto se le va a cobrar antes de enviar la transaccion.
        s_zonePrices[1] = 1500e18; // fraccion  (tap-in y tap-out en la misma zona)
        s_zonePrices[2] = 3000e18; // 1 banda   (p.ej. Portal Norte -> Chia)
        s_zonePrices[3] = 4000e18; // 2 bandas  (p.ej. Chia -> Tabio)
        s_zonePrices[4] = 5000e18; // 3 bandas  (p.ej. Portal Norte -> Tabio)
    }

    /// @notice El validador cobra el pasaje directamente, pagando su propio gas en CELO nativo.
    /// @param _user Wallet del pasajero a quien se le descuenta el pasaje.
    /// @param _busId Identificador del bus que realiza el cobro.
    /// @param _zoneId Tarifa del viaje; es la clave de precio, no un lugar.
    /// @param _originZone Zona del corredor donde el pasajero hizo tap-in.
    /// @param _destinationZone Zona donde hizo tap-out.
    /// @param _durationSeconds Duracion del viaje en segundos, medida por el validador.
    function collectFare(
        address _user,
        uint256 _busId,
        uint256 _zoneId,
        uint256 _originZone,
        uint256 _destinationZone,
        uint256 _durationSeconds
    ) external onlyRole(VALIDATOR_ROLE) {
        _collectFare(_user, _busId, _zoneId, _originZone, _destinationZone, _durationSeconds, msg.sender);
    }

    /**
     * @notice Retransmite un cobro autorizado por firma EIP-712 de un validador.
     * @dev Cualquiera puede llamar esta funcion (p.ej. un relayer que paga el gas en USDm/COPm);
     * la autorizacion viene de la firma, no de quien envia la transaccion. Sigue sin mover VIAN
     * en la transaccion que la firma protege — protege el evento ("esto paso"), no el activo.
     * @param _user Wallet del pasajero a quien se le descuenta el pasaje.
     * @param _busId Identificador del bus que realiza el cobro.
     * @param _zoneId Tarifa del viaje; es la clave de precio, no un lugar.
     * @param _originZone Zona del corredor donde el pasajero hizo tap-in.
     * @param _destinationZone Zona donde hizo tap-out.
     * @param _durationSeconds Duracion del viaje en segundos, medida por el validador.
     * @param _nonce Nonce esperado del validador firmante (anti-replay).
     * @param _signature Firma EIP-712 del validador sobre todos los campos anteriores mas el nonce.
     */
    function collectFareWithSig(
        address _user,
        uint256 _busId,
        uint256 _zoneId,
        uint256 _originZone,
        uint256 _destinationZone,
        uint256 _durationSeconds,
        uint256 _nonce,
        bytes calldata _signature
    ) external {
        bytes32 structHash = keccak256(
            abi.encode(
                COLLECT_FARE_TYPEHASH, _user, _busId, _zoneId, _originZone, _destinationZone, _durationSeconds, _nonce
            )
        );
        bytes32 digest = _hashTypedDataV4(structHash);
        address signer = ECDSA.recoverCalldata(digest, _signature);

        if (!hasRole(VALIDATOR_ROLE, signer)) revert VIA_Operator__FirmanteNoAutorizado();
        if (_nonce != s_nonces[signer]) revert VIA_Operator__NonceInvalido();
        s_nonces[signer]++;

        _collectFare(_user, _busId, _zoneId, _originZone, _destinationZone, _durationSeconds, signer);
    }

    /**
     * @notice Procesa una recarga confirmada: paga primero cualquier deuda pendiente del pasajero
     * y mintea VIAN por el resto.
     * @dev `onlyRole(RECHARGER_ROLE)` — el backend, tras verificar el pago contra la API de la
     * pasarela (nunca contra el payload del webhook a secas, ver backend/src/recharge.ts). Idempotente por
     * `_paymentRef`: reintentar el mismo webhook, o reenviarlo, no vuelve a mintear.
     * @param _user Wallet MiniPay del pasajero que recargo.
     * @param _copAmount Monto pagado, en la unidad minima de VIAN (18 decimales; 1 VIAN = 1 COP).
     * @param _paymentRef Referencia unica del pago en la pasarela (p.ej. su transaction id).
     */
    function recharge(address _user, uint256 _copAmount, bytes32 _paymentRef) external onlyRole(RECHARGER_ROLE) {
        if (s_processedPayments[_paymentRef]) revert VIA_Operator__PagoYaProcesado();
        s_processedPayments[_paymentRef] = true;

        uint256 debt = s_debt[_user];
        uint256 debtRepaid = debt < _copAmount ? debt : _copAmount;
        uint256 netMinted = _copAmount - debtRepaid;

        if (debtRepaid > 0) s_debt[_user] = debt - debtRepaid;
        if (netMinted > 0) i_vian.mint(_user, netMinted);

        emit Recharged(_user, _copAmount, debtRepaid, netMinted, _paymentRef, block.timestamp);
    }

    /// @notice Actualiza el precio de una zona tarifaria.
    /// @param _zoneId Zona a actualizar.
    /// @param _amount Nuevo precio, en la unidad minima de VIAN.
    function setZonePrice(uint256 _zoneId, uint256 _amount) external onlyRole(DEFAULT_ADMIN_ROLE) {
        s_zonePrices[_zoneId] = _amount;
    }

    /// @notice Asigna la categoria tarifaria de un pasajero (estudiante, adulto mayor, etc.).
    /// @dev No verifica elegibilidad — eso es un proceso fuera de este contrato (documentos,
    /// convenio con universidades, etc.). Este contrato solo aplica el descuento que corresponda
    /// a la categoria ya asignada.
    /// @param _user Wallet del pasajero.
    /// @param _category Categoria a asignar.
    function setFareCategory(address _user, FareCategory _category) external onlyRole(DEFAULT_ADMIN_ROLE) {
        s_fareCategory[_user] = _category;
        emit FareCategoryUpdated(_user, _category);
    }

    /// @notice Fija el descuento de una categoria tarifaria sobre el precio base de cada zona.
    /// @param _category Categoria a configurar.
    /// @param _discountBps Descuento en basis points (10_000 = 100%). Revierte por encima de eso.
    function setCategoryDiscount(FareCategory _category, uint256 _discountBps) external onlyRole(DEFAULT_ADMIN_ROLE) {
        if (_discountBps > 10_000) revert VIA_Operator__DescuentoInvalido();
        s_categoryDiscountBps[_category] = _discountBps;
        emit CategoryDiscountUpdated(_category, _discountBps);
    }

    /// @notice Asigna que cooperativa opera un bus, para la liquidacion diaria fuera de cadena.
    /// @param _busId Identificador del bus.
    /// @param _operatorId Id opaco de la cooperativa (los datos bancarios viven fuera de cadena).
    function setBusOperator(uint256 _busId, uint256 _operatorId) external onlyRole(DEFAULT_ADMIN_ROLE) {
        s_busOperator[_busId] = _operatorId;
        emit BusOperatorUpdated(_busId, _operatorId);
    }

    /// @notice Desactiva un bus de inmediato si hay sospecha de robo o mal uso del validador.
    /// @param _busAddress Wallet del validador (bus) a desactivar.
    function deactivateBus(address _busAddress) external onlyRole(DEFAULT_ADMIN_ROLE) {
        revokeRole(VALIDATOR_ROLE, _busAddress);
        emit ValidatorDeactivated(_busAddress, block.timestamp);
    }

    /**
     * @dev Descuenta el pasaje quemando VIAN del pasajero. Si el saldo no alcanza, quema lo que
     * hay y el resto queda como deuda ("prestamo de un pasaje") — nunca se rechaza el cobro por
     * falta de saldo, eso ya lo filtro el validador en el tap-in (ver firmware/, pendiente). Un
     * segundo prestamo mientras el primero sigue sin pagarse si se rechaza: `s_debt[_user] > 0`
     * es la unica condicion que bloquea el cobro.
     * @dev El tope diario se cuenta por VALIDADOR (quien realmente firmo/envio), no por `_busId`:
     * `_busId` lo declara quien llama y no esta atado criptograficamente a nada, asi que un
     * validador comprometido podria repartir cobros entre varios busId inventados para evadir un
     * tope que contara por bus. Contarlo por la identidad autenticada acota el dano real de una
     * llave robada, que es el objetivo del tope.
     * @dev Las zonas de origen/destino y la duracion no se validan contra el precio: el contrato
     * cobra por `_zoneId` y emite las otras tres como datos del recibo. Quien firma el cobro es un
     * validador autorizado, y es el que vio el tap — el modelo de confianza no cambia.
     * @dev El descuento por categoria tarifaria (ver FareCategory) se aplica aqui, aunque hoy
     * siempre da 0: es terreno preparado para cuando exista el proceso de verificacion, no una
     * funcionalidad activa.
     */
    function _collectFare(
        address _user,
        uint256 _busId,
        uint256 _zoneId,
        uint256 _originZone,
        uint256 _destinationZone,
        uint256 _durationSeconds,
        address _validator
    ) private {
        uint256 price = _priceForUser(_user, _zoneId);

        uint256 today = block.timestamp / 1 days;
        if (s_dailyFareCount[_validator][today] >= MAX_DAILY_FARES_PER_VALIDATOR) {
            revert VIA_Operator__TopeDiarioExcedido();
        }
        s_dailyFareCount[_validator][today]++;

        if (s_debt[_user] > 0) revert VIA_Operator__DeudaPendiente();

        uint256 userFaresToday = ++s_userDailyFareCount[_user][today];
        if (userFaresToday == RESALE_ALERT_THRESHOLD) {
            emit HighFrequencyUsage(_user, userFaresToday, today);
        }

        uint256 balance = i_vian.balanceOf(_user);
        if (balance >= price) {
            i_vian.burn(_user, price);
        } else {
            if (balance > 0) i_vian.burn(_user, balance);
            uint256 debt = price - balance;
            s_debt[_user] = debt;
            emit FareLoanIssued(_user, _busId, debt, block.timestamp);
        }

        emit FarePaid(_user, price, _busId, _zoneId, _originZone, _destinationZone, _durationSeconds, block.timestamp);
    }

    /// @dev Precio de una zona ya con el descuento de categoria del pasajero aplicado. Separada de
    /// `_collectFare` para no sumarle otras dos variables locales ahi — con los 7 parametros que ya
    /// tiene, eso hacia fallar la compilacion con "Stack too deep" (mismo problema, y misma
    /// solucion, que `_signCollectFare`/`_signStructHash` en el archivo de tests).
    function _priceForUser(address _user, uint256 _zoneId) private view returns (uint256) {
        uint256 basePrice = s_zonePrices[_zoneId];
        if (basePrice == 0) revert VIA_Operator__ZonaNoConfigurada();

        uint256 discountBps = s_categoryDiscountBps[s_fareCategory[_user]];
        return basePrice - (basePrice * discountBps / 10_000);
    }

    /*//////////////////////////////////////////////////////////////////////
                          VIEW & PURE FUNCTIONS (GETTERS)
    //////////////////////////////////////////////////////////////////////*/

    /// @notice Devuelve el precio configurado para una zona tarifaria.
    function getZonePrice(uint256 _zoneId) external view returns (uint256) {
        return s_zonePrices[_zoneId];
    }

    /// @notice Devuelve el siguiente nonce esperado para un validador (para que firme su proximo cobro).
    function getNonce(address _validator) external view returns (uint256) {
        return s_nonces[_validator];
    }

    /// @notice Devuelve VIAN, el vale de servicio usado para pagar pasajes.
    function getVianToken() external view returns (VIAN) {
        return i_vian;
    }

    /// @notice Devuelve la cooperativa que opera un bus (id opaco, sin datos bancarios on-chain).
    function getBusOperator(uint256 _busId) external view returns (uint256) {
        return s_busOperator[_busId];
    }

    /// @notice Devuelve la deuda pendiente de un pasajero por un pasaje que su saldo no cubrio.
    function getDebt(address _user) external view returns (uint256) {
        return s_debt[_user];
    }

    /// @notice Devuelve cuantos pasajes ya cobro un validador en un dia dado
    /// (`block.timestamp / 1 days`), para verificar el tope de MAX_DAILY_FARES_PER_VALIDATOR.
    function getDailyFareCount(address _validator, uint256 _day) external view returns (uint256) {
        return s_dailyFareCount[_validator][_day];
    }

    /// @notice Devuelve cuantos pasajes ya pago una wallet de pasajero en un dia dado
    /// (`block.timestamp / 1 days`), para verificar RESALE_ALERT_THRESHOLD.
    function getUserDailyFareCount(address _user, uint256 _day) external view returns (uint256) {
        return s_userDailyFareCount[_user][_day];
    }

    /// @notice Devuelve la categoria tarifaria asignada a un pasajero (REGULAR por defecto).
    function getFareCategory(address _user) external view returns (FareCategory) {
        return s_fareCategory[_user];
    }

    /// @notice Devuelve el descuento configurado para una categoria, en basis points.
    function getCategoryDiscountBps(FareCategory _category) external view returns (uint256) {
        return s_categoryDiscountBps[_category];
    }
}
