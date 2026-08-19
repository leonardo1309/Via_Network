// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import {Script, console} from "forge-std/Script.sol";
import {VIA_Operator} from "../src/VIA_Operator.sol";
import {VIAN} from "../src/VIAN.sol";

contract DeployVIA is Script {
    /// @dev Chain ID por defecto de Anvil — usado para decidir como firmar (ver `run`).
    uint256 public constant LOCAL_CHAIN_ID = 31337;

    function run() external returns (VIA_Operator, VIAN) {
        // Anvil local: firma con PRIVATE_KEY (una cuenta de prueba publica de Anvil, sin fondos
        // reales en riesgo). Celo Sepolia/Mainnet: sin argumentos — firma con un keystore cifrado
        // via `--account <nombre> --sender <direccion>` (ver README), para no exponer una llave
        // real en texto plano en .env.
        if (block.chainid == LOCAL_CHAIN_ID) {
            vm.startBroadcast(vm.envUint("PRIVATE_KEY"));
        } else {
            vm.startBroadcast();
        }

        // VIAN ya no es un stablecoin externo con direccion distinta por red (como lo era COPm) —
        // es nuestro propio token, asi que se despliega junto con el operador en cualquier chain,
        // sin la rama por-red que antes vivia en HelperConfig.s.sol.
        VIAN vian = new VIAN(msg.sender);
        VIA_Operator operator = new VIA_Operator(address(vian));

        // El operador necesita poder mintear (recargas) y quemar (cobros) VIAN. Sin esto el
        // contrato queda desplegado pero inservible.
        vian.grantRole(vian.MINTER_ROLE(), address(operator));
        vian.grantRole(vian.BURNER_ROLE(), address(operator));

        vm.stopBroadcast();

        console.log("VIAN deployed at:", address(vian));
        console.log("VIA_Operator deployed at:", address(operator));

        return (operator, vian);
    }
}
