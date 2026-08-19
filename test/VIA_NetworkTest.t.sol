// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import "forge-std/Test.sol";
import {
    VIA_Operator,
    VIA_Operator__ZonaNoConfigurada,
    VIA_Operator__DeudaPendiente,
    VIA_Operator__PagoYaProcesado,
    VIA_Operator__TopeDiarioExcedido,
    VIA_Operator__DescuentoInvalido
} from "../src/VIA_Operator.sol";
import {VIAN, VIAN__Intransferible} from "../src/VIAN.sol";

contract VIANetworkTest is Test {
    VIAN public vian;
    VIA_Operator public operator;

    // Usuarios de prueba
    address public admin = address(1);
    address public busValidador = address(2);
    address public pasajero = address(3);
    address public recharger = address(6);

    // Validador con llave privada conocida, para poder firmar EIP-712 en los tests
    uint256 public constant VALIDADOR_RELAYER_PK = 0xA11CE;
    address public validadorRelayer;

    bytes32 public constant COLLECT_FARE_TYPEHASH = keccak256(
        "CollectFare(address user,uint256 busId,uint256 zoneId,uint256 originZone,uint256 destinationZone,uint256 durationSeconds,uint256 nonce)"
    );

    // Trayecto de referencia para las pruebas que no verifican el recibo en si: fraccion dentro de
    // la zona 1 (origen = destino), 15 minutos.
    uint256 internal constant ORIGEN = 1;
    uint256 internal constant DESTINO = 1;
    uint256 internal constant DURACION = 900;

    uint256 internal _paymentRefNonce;

    function setUp() public {
        validadorRelayer = vm.addr(VALIDADOR_RELAYER_PK);

        vm.startPrank(admin);

        // 1. Desplegar VIAN y el operador, y darle al operador los roles para mover VIAN
        vian = new VIAN(admin);
        operator = new VIA_Operator(address(vian));
        vian.grantRole(vian.MINTER_ROLE(), address(operator));
        vian.grantRole(vian.BURNER_ROLE(), address(operator));

        // 2. Configurar roles: el bus fisico y el validador-relayer pueden cobrar; el backend
        // (aqui, `recharger`) puede procesar recargas
        operator.grantRole(operator.VALIDATOR_ROLE(), busValidador);
        operator.grantRole(operator.VALIDATOR_ROLE(), validadorRelayer);
        operator.grantRole(operator.RECHARGER_ROLE(), recharger);

        vm.stopPrank();

        // 3. Recargar al pasajero a traves del flujo real (recharge), no minteando VIAN por un
        // atajo — asi los tests ejercitan el mismo camino de produccion que usaria el backend.
        _recharge(pasajero, 10_000e18, "recarga-inicial-pasajero");
    }

    /// @dev Recarga usando una referencia de pago unica por llamada, para no chocar con la
    /// idempotencia de `recharge` entre distintos tests o dentro del mismo test.
    function _recharge(address user, uint256 copAmount, string memory label) internal returns (bytes32 ref) {
        ref = keccak256(abi.encodePacked(label, _paymentRefNonce++));
        vm.prank(recharger);
        operator.recharge(user, copAmount, ref);
    }

    /// @dev Cobra la tarifa mas barata (zona 1) desde busValidador, variando solo el busId — usado
    /// por las pruebas del tope diario para demostrar que el conteo es por validador, no por bus.
    function _collectFareCheapAsBusValidador(uint256 busId) internal {
        vm.prank(busValidador);
        operator.collectFare(pasajero, busId, 1, ORIGEN, DESTINO, DURACION);
    }

    /// @dev Firmar esta partido en dos funciones a proposito: con los 8 campos del cobro mas los
    /// locales del digest, `privateKey` quedaba demasiado abajo en la pila y el compilador fallaba
    /// con "Stack too deep". Al separar la firma, esa funcion solo recibe 2 argumentos.
    function _signCollectFare(
        uint256 privateKey,
        address user,
        uint256 busId,
        uint256 zoneId,
        uint256 originZone,
        uint256 destinationZone,
        uint256 durationSeconds,
        uint256 nonce
    ) internal view returns (bytes memory) {
        return _signStructHash(
            privateKey,
            keccak256(
                abi.encode(
                    COLLECT_FARE_TYPEHASH, user, busId, zoneId, originZone, destinationZone, durationSeconds, nonce
                )
            )
        );
    }

    function _signStructHash(uint256 privateKey, bytes32 structHash) internal view returns (bytes memory) {
        bytes32 domainSeparator = keccak256(
            abi.encode(
                keccak256("EIP712Domain(string name,string version,uint256 chainId,address verifyingContract)"),
                keccak256(bytes("VIA_Operator")),
                keccak256(bytes("1")),
                block.chainid,
                address(operator)
            )
        );

        bytes32 digest = keccak256(abi.encodePacked("\x19\x01", domainSeparator, structHash));
        (uint8 v, bytes32 r, bytes32 s) = vm.sign(privateKey, digest);
        return abi.encodePacked(r, s, v);
    }

    // TEST 1: Verificar que el pasajero recibio VIAN por la recarga inicial de setUp
    function test_InitialBalance() public view {
        assertEq(vian.balanceOf(pasajero), 10_000e18);
    }

    // TEST 2: Cobro de pasaje exitoso (Urbano - Zona 1) — se quema VIAN del pasajero. Ya no hay
    // tesoreria on-chain: la liquidacion a la cooperativa es en pesos, fuera de cadena.
    function test_CollectFare_Success() public {
        uint256 balanceInicial = vian.balanceOf(pasajero);
        uint256 supplyInicial = vian.totalSupply();
        uint256 precioZona1 = operator.getZonePrice(1);

        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);

        assertEq(vian.balanceOf(pasajero), balanceInicial - precioZona1);
        assertEq(vian.totalSupply(), supplyInicial - precioZona1);
    }

    // TEST 3: Seguridad - Un usuario no puede cobrarse a si mismo
    function test_Security_OnlyValidatorCanCollect() public {
        vm.prank(pasajero);
        vm.expectRevert();
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);
    }

    // TEST: Saldo insuficiente NO revierte el cobro — se quema lo que hay y el resto queda como
    // deuda ("prestamo de un pasaje", como TuLlave/ConectaSabana). El pasajero ya se subio al bus;
    // esperar a que se baje para descubrir que no puede pagar no tiene salida.
    function test_CollectFare_InsufficientBalance_IssuesLoan() public {
        address pasajeroCorto = address(7);
        _recharge(pasajeroCorto, 1_000e18, "saldo-corto");

        vm.expectEmit(true, true, false, true, address(operator));
        emit VIA_Operator.FareLoanIssued(pasajeroCorto, 101, 3_000e18, block.timestamp);

        vm.prank(busValidador);
        operator.collectFare(pasajeroCorto, 101, 3, 2, 4, 1500); // zona 3 = 4000e18, tiene 1000e18

        assertEq(vian.balanceOf(pasajeroCorto), 0, "se quema todo lo que tenia");
        assertEq(operator.getDebt(pasajeroCorto), 3_000e18, "el resto queda de deuda");
    }

    // TEST: Sin saldo alguno, todo el pasaje queda como deuda — caso extremo del prestamo.
    function test_CollectFare_ZeroBalance_IssuesFullLoan() public {
        address pasajeroSinSaldo = address(8);

        vm.prank(busValidador);
        operator.collectFare(pasajeroSinSaldo, 101, 1, ORIGEN, DESTINO, DURACION);

        assertEq(operator.getDebt(pasajeroSinSaldo), operator.getZonePrice(1));
    }

    // TEST: Con una deuda pendiente, un segundo viaje se rechaza — solo hay un prestamo vivo a la
    // vez, hasta que se pague con una recarga.
    function test_CollectFare_RevertsWithPendingDebt() public {
        address pasajeroCorto = address(7);
        _recharge(pasajeroCorto, 1_000e18, "saldo-corto");

        vm.prank(busValidador);
        operator.collectFare(pasajeroCorto, 101, 3, 2, 4, 1500); // genera deuda de 3000e18

        vm.prank(busValidador);
        vm.expectRevert(VIA_Operator__DeudaPendiente.selector);
        operator.collectFare(pasajeroCorto, 101, 1, ORIGEN, DESTINO, DURACION);
    }

    // TEST: Una recarga paga primero la deuda pendiente y solo mintea VIAN por el resto.
    function test_Recharge_RepaysDebtFirst() public {
        address pasajeroCorto = address(7);
        _recharge(pasajeroCorto, 1_000e18, "saldo-corto");

        vm.prank(busValidador);
        operator.collectFare(pasajeroCorto, 101, 3, 2, 4, 1500); // deuda = 3000e18, saldo = 0

        vm.expectEmit(true, true, true, true, address(operator));
        emit VIA_Operator.Recharged(
            pasajeroCorto, 5_000e18, 3_000e18, 2_000e18, keccak256("recarga-post-deuda0"), block.timestamp
        );

        vm.prank(recharger);
        operator.recharge(pasajeroCorto, 5_000e18, keccak256("recarga-post-deuda0"));

        assertEq(operator.getDebt(pasajeroCorto), 0, "la deuda queda saldada");
        assertEq(vian.balanceOf(pasajeroCorto), 2_000e18, "solo el remanente se acredita como saldo");
    }

    // TEST: Una recarga menor a la deuda se aplica entera a pagarla — no se mintea VIAN todavia.
    function test_Recharge_PartialDebtRepayment() public {
        address pasajeroCorto = address(7);
        _recharge(pasajeroCorto, 1_000e18, "saldo-corto");

        vm.prank(busValidador);
        operator.collectFare(pasajeroCorto, 101, 3, 2, 4, 1500); // deuda = 3000e18

        vm.prank(recharger);
        operator.recharge(pasajeroCorto, 1_000e18, keccak256("abono-parcial"));

        assertEq(operator.getDebt(pasajeroCorto), 2_000e18);
        assertEq(vian.balanceOf(pasajeroCorto), 0, "todavia no queda nada como saldo disponible");
    }

    // TEST: La misma referencia de pago no puede procesarse dos veces — protege contra un webhook
    // reintentado o interceptado y reenviado.
    function test_Recharge_RejectsDuplicatePaymentRef() public {
        bytes32 ref = keccak256("pago-unico-epayco-123");
        vm.prank(recharger);
        operator.recharge(pasajero, 1_000e18, ref);

        vm.prank(recharger);
        vm.expectRevert(VIA_Operator__PagoYaProcesado.selector);
        operator.recharge(pasajero, 1_000e18, ref);
    }

    // TEST: Solo el backend (RECHARGER_ROLE) puede procesar recargas.
    function test_Recharge_OnlyRecharger() public {
        vm.prank(pasajero);
        vm.expectRevert();
        operator.recharge(pasajero, 1_000e18, keccak256("recarga-no-autorizada"));
    }

    // TEST: VIAN no se puede transferir entre pasajeros — es un vale de servicio, no una moneda.
    function test_VIAN_Intransferible() public {
        vm.prank(pasajero);
        vm.expectRevert(VIAN__Intransferible.selector);
        vian.transfer(address(9), 1e18);
    }

    // TEST: Mintear o quemar VIAN sin el rol correspondiente revierte.
    function test_VIAN_OnlyRolesCanMintBurn() public {
        vm.prank(pasajero);
        vm.expectRevert();
        vian.mint(pasajero, 1e18);

        vm.prank(pasajero);
        vm.expectRevert();
        vian.burn(pasajero, 1e18);
    }

    // TEST: Un validador no puede cobrar mas de MAX_DAILY_FARES_PER_VALIDATOR pasajes en un dia.
    // Se varia el busId en cada vuelta a proposito: el tope cuenta por VALIDADOR (quien firma o
    // envia), no por busId, que es un dato autodeclarado sin ninguna atadura criptografica — un
    // validador comprometido podria repartir cobros entre busId inventados para evadir un tope
    // que contara por bus.
    function test_DailyCap_BlocksAfterLimit() public {
        _recharge(pasajero, 300_000e18, "fondos-tope-diario");

        uint256 max = operator.MAX_DAILY_FARES_PER_VALIDATOR();
        for (uint256 i = 0; i < max; i++) {
            _collectFareCheapAsBusValidador(100 + i);
        }

        vm.prank(busValidador);
        vm.expectRevert(VIA_Operator__TopeDiarioExcedido.selector);
        operator.collectFare(pasajero, 999, 1, ORIGEN, DESTINO, DURACION);
    }

    // TEST: El tope diario se reinicia al pasar la medianoche (el siguiente dia calendario).
    function test_DailyCap_ResetsNextDay() public {
        _recharge(pasajero, 300_000e18, "fondos-tope-diario");

        uint256 max = operator.MAX_DAILY_FARES_PER_VALIDATOR();
        for (uint256 i = 0; i < max; i++) {
            _collectFareCheapAsBusValidador(100 + i);
        }

        vm.warp(block.timestamp + 1 days);
        _collectFareCheapAsBusValidador(999);

        assertEq(operator.getDailyFareCount(busValidador, block.timestamp / 1 days), 1);
    }

    // TEST: HighFrequencyUsage se emite UNA sola vez, justo al cruzar RESALE_ALERT_THRESHOLD — no
    // en cada viaje despues, ni antes de llegar al umbral.
    function test_HighFrequencyUsage_EmitsOnceAtThreshold() public {
        _recharge(pasajero, 300_000e18, "fondos-frecuencia");

        uint256 threshold = operator.RESALE_ALERT_THRESHOLD();
        for (uint256 i = 0; i < threshold - 1; i++) {
            _collectFareCheapAsBusValidador(100 + i);
        }

        vm.expectEmit(true, false, false, true, address(operator));
        emit VIA_Operator.HighFrequencyUsage(pasajero, threshold, block.timestamp / 1 days);
        _collectFareCheapAsBusValidador(999);

        // Un viaje mas despues del umbral no vuelve a emitir el evento.
        bytes32 highFrequencyTopic = keccak256("HighFrequencyUsage(address,uint256,uint256)");
        vm.recordLogs();
        _collectFareCheapAsBusValidador(1000);
        Vm.Log[] memory logs = vm.getRecordedLogs();
        for (uint256 i = 0; i < logs.length; i++) {
            assertTrue(logs[i].topics[0] != highFrequencyTopic, "no debe repetirse tras el primer cruce");
        }
    }

    // TEST: Cruzar RESALE_ALERT_THRESHOLD es solo una señal — el pasajero sigue pudiendo viajar,
    // a diferencia del tope duro por validador.
    function test_HighFrequencyUsage_DoesNotBlockBoarding() public {
        _recharge(pasajero, 300_000e18, "fondos-frecuencia");

        uint256 threshold = operator.RESALE_ALERT_THRESHOLD();
        for (uint256 i = 0; i < threshold + 5; i++) {
            _collectFareCheapAsBusValidador(100 + i);
        }

        assertEq(operator.getUserDailyFareCount(pasajero, block.timestamp / 1 days), threshold + 5);
    }

    // TEST: Las 4 tarifas del corredor quedan configuradas en el constructor.
    // Estos valores DEBEN coincidir con TARIFF_COP de firmware/lib/via_core/via_fare.cpp — es la
    // tabla que el validador usa para mostrarle al pasajero cuanto se le va a cobrar antes de
    // enviar la transaccion. Si se cambian aqui hay que cambiarlos alla (y al reves).
    function test_ZonePrices_MatchFirmwareFareTable() public view {
        assertEq(operator.getZonePrice(1), 1500e18, "tarifa 1: fraccion");
        assertEq(operator.getZonePrice(2), 3000e18, "tarifa 2: 1 banda");
        assertEq(operator.getZonePrice(3), 4000e18, "tarifa 3: 2 bandas (Chia -> Tabio)");
        assertEq(operator.getZonePrice(4), 5000e18, "tarifa 4: 3 bandas");
    }

    // TEST: Cobrar una zona sin precio configurado revierte en vez de cobrar 0.
    function test_CollectFare_RevertsOnUnconfiguredZone() public {
        vm.prank(busValidador);
        vm.expectRevert(VIA_Operator__ZonaNoConfigurada.selector);
        operator.collectFare(pasajero, 101, 99, ORIGEN, DESTINO, DURACION);
    }

    // TEST: El tramo Chia -> Tabio (tarifa 3) cobra 4000 VIAN al pasajero.
    function test_CollectFare_ChiaTabioSegment() public {
        uint256 balanceInicial = vian.balanceOf(pasajero);

        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 3, 2, 4, 1500); // zoneId 3 = 2 bandas = Chia (2) -> Tabio (4)

        assertEq(vian.balanceOf(pasajero), balanceInicial - 4000e18);
    }

    // TEST: El recibo emitido lleva el trayecto y la duracion — es lo que lee la MiniApp para
    // mostrar "Chia -> Tabio · 25 min". Sin estos campos solo se podria mostrar la tarifa, que no
    // le dice nada al pasajero. La duracion ademas solo existe aqui: el tap-in nunca llega a la
    // cadena, asi que si no se emite en el cobro se pierde.
    function test_FarePaid_EmitsRouteAndDuration() public {
        vm.expectEmit(true, true, true, true, address(operator));
        emit VIA_Operator.FarePaid(pasajero, 4000e18, 101, 3, 2, 4, 1500, block.timestamp);

        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 3, 2, 4, 1500); // Chia (2) -> Tabio (4) en 25 minutos
    }

    // TEST 5: Cambio de tarifas por el Admin
    function test_Admin_UpdatePrice() public {
        vm.prank(admin);
        operator.setZonePrice(1, 2000);

        assertEq(operator.getZonePrice(1), 2000);
    }

    function test_Gas_CollectFare() public {
        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);
    }

    // TEST: Relayer retransmite un cobro firmado (EIP-712) por el validador
    function test_CollectFareWithSig_Success() public {
        uint256 balanceInicial = vian.balanceOf(pasajero);
        uint256 precioZona1 = operator.getZonePrice(1);
        uint256 nonce = operator.getNonce(validadorRelayer);

        bytes memory signature =
            _signCollectFare(VALIDADOR_RELAYER_PK, pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce);

        // Cualquiera (un relayer sin VALIDATOR_ROLE) puede enviar la transaccion;
        // la autorizacion viene de la firma, no de quien paga el gas.
        address relayer = address(99);
        vm.prank(relayer);
        operator.collectFareWithSig(pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce, signature);

        assertEq(vian.balanceOf(pasajero), balanceInicial - precioZona1);
        assertEq(operator.getNonce(validadorRelayer), nonce + 1);
    }

    // TEST: Un relayer no puede reutilizar (replay) la misma firma dos veces
    function test_CollectFareWithSig_RechazaReplay() public {
        uint256 nonce = operator.getNonce(validadorRelayer);
        bytes memory signature =
            _signCollectFare(VALIDADOR_RELAYER_PK, pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce);

        operator.collectFareWithSig(pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce, signature);

        vm.expectRevert();
        operator.collectFareWithSig(pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce, signature);
    }

    // TEST: Una firma de una cuenta sin VALIDATOR_ROLE debe ser rechazada
    function test_CollectFareWithSig_RechazaFirmanteNoAutorizado() public {
        uint256 pasajeroPk = 0xB0B;
        uint256 nonce = operator.getNonce(vm.addr(pasajeroPk));

        bytes memory signature = _signCollectFare(pasajeroPk, pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce);

        vm.expectRevert();
        operator.collectFareWithSig(pasajero, 101, 1, ORIGEN, DESTINO, DURACION, nonce, signature);
    }

    // TEST 6: Desactivar un bus y verificar que no pueda cobrar
    function test_DeactivateBus() public {
        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);

        vm.prank(admin);
        operator.deactivateBus(busValidador);

        vm.prank(busValidador);
        vm.expectRevert();
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);
    }

    // TEST: El registro de que cooperativa opera un bus, usado por la liquidacion diaria fuera de
    // cadena (backend/settlement.ts).
    function test_SetBusOperator() public {
        vm.prank(admin);
        operator.setBusOperator(101, 7);

        assertEq(operator.getBusOperator(101), 7);
    }

    // TEST: Sin categoria ni descuento configurados (el estado por defecto de cualquier wallet
    // nueva), el cobro da exactamente lo mismo que antes de que existiera FareCategory — esto es
    // lo que garantiza que agregar el terreno preparado no cambio nada del comportamiento actual.
    function test_FareCategory_DefaultsDoNotChangePrice() public {
        assertEq(uint8(operator.getFareCategory(pasajero)), uint8(VIA_Operator.FareCategory.REGULAR));
        assertEq(operator.getCategoryDiscountBps(VIA_Operator.FareCategory.REGULAR), 0);

        uint256 balanceInicial = vian.balanceOf(pasajero);
        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);

        assertEq(vian.balanceOf(pasajero), balanceInicial - operator.getZonePrice(1));
    }

    // TEST: Con una categoria y un descuento configurados, el cobro aplica el porcentaje sobre el
    // precio base de la zona.
    function test_FareCategory_AppliesDiscount() public {
        vm.startPrank(admin);
        operator.setFareCategory(pasajero, VIA_Operator.FareCategory.ESTUDIANTE);
        operator.setCategoryDiscount(VIA_Operator.FareCategory.ESTUDIANTE, 5000); // 50%
        vm.stopPrank();

        uint256 balanceInicial = vian.balanceOf(pasajero);
        uint256 precioConDescuento = operator.getZonePrice(1) / 2;

        vm.expectEmit(true, true, true, true, address(operator));
        emit VIA_Operator.FarePaid(pasajero, precioConDescuento, 101, 1, ORIGEN, DESTINO, DURACION, block.timestamp);

        vm.prank(busValidador);
        operator.collectFare(pasajero, 101, 1, ORIGEN, DESTINO, DURACION);

        assertEq(vian.balanceOf(pasajero), balanceInicial - precioConDescuento);
    }

    // TEST: Un descuento por encima de 100% revierte en vez de dejar un precio negativo/absurdo.
    function test_SetCategoryDiscount_RevertsAboveMax() public {
        vm.prank(admin);
        vm.expectRevert(VIA_Operator__DescuentoInvalido.selector);
        operator.setCategoryDiscount(VIA_Operator.FareCategory.ESTUDIANTE, 10_001);
    }

    // TEST: Solo el admin puede asignar categorias o configurar descuentos.
    function test_FareCategory_OnlyAdmin() public {
        vm.prank(pasajero);
        vm.expectRevert();
        operator.setFareCategory(pasajero, VIA_Operator.FareCategory.ESTUDIANTE);

        vm.prank(pasajero);
        vm.expectRevert();
        operator.setCategoryDiscount(VIA_Operator.FareCategory.ESTUDIANTE, 5000);
    }
}
