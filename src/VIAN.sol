// SPDX-License-Identifier: MIT
pragma solidity ^0.8.20;

import {ERC20} from "@openzeppelin/contracts/token/ERC20/ERC20.sol";
import {AccessControl} from "@openzeppelin/contracts/access/AccessControl.sol";

/*//////////////////////////////////////////////////////////////////////
                                 ERRORS
//////////////////////////////////////////////////////////////////////*/
error VIAN__Intransferible();

/**
 * @title VIAN
 * @author Via Network
 * @notice Vale de servicio de circuito cerrado para pagar pasajes en Via Network. No es un
 * stablecoin: no tiene peg cambiario que defender ni reservas que respaldarlo.
 * @dev Solo direcciones con MINTER_ROLE/BURNER_ROLE (en la practica, unicamente VIA_Operator)
 * pueden mintear o quemar. No es transferible entre pasajeros — ver `_update`. La tasa es fija,
 * 1 VIAN = 1 COP, con los 18 decimales estandar de ERC20, asi que ningun otro contrato necesita
 * aplicar un factor de conversion.
 */
contract VIAN is ERC20, AccessControl {
    /*//////////////////////////////////////////////////////////////////////
                               STATE VARIABLES
    //////////////////////////////////////////////////////////////////////*/
    bytes32 public constant MINTER_ROLE = keccak256("MINTER_ROLE");
    bytes32 public constant BURNER_ROLE = keccak256("BURNER_ROLE");

    /*//////////////////////////////////////////////////////////////////////
                                  FUNCTIONS
    //////////////////////////////////////////////////////////////////////*/

    /// @param _admin Cuenta que recibe DEFAULT_ADMIN_ROLE (otorga MINTER_ROLE/BURNER_ROLE despues
    /// del deploy — ver script/Deploy.s.sol, que se lo da a VIA_Operator).
    constructor(address _admin) ERC20("VIAN", "VIAN") {
        _grantRole(DEFAULT_ADMIN_ROLE, _admin);
    }

    /// @notice Mintea VIAN a la wallet de un pasajero al confirmarse una recarga en pesos.
    /// @param _to Wallet MiniPay del pasajero.
    /// @param _amount Monto en la unidad minima del token (18 decimales; 1 VIAN = 1 COP).
    function mint(address _to, uint256 _amount) external onlyRole(MINTER_ROLE) {
        _mint(_to, _amount);
    }

    /// @notice Quema VIAN de la wallet de un pasajero al cobrar un pasaje.
    /// @dev Sin allowance: BURNER_ROLE puede quemar sin importar lo que el pasajero haya
    /// aprobado (de hecho no aprueba nada). La proteccion del pasajero no viene del allowance —
    /// viene de que el monto lo fija VIA_Operator (s_zonePrices), no quien llama, y de que solo
    /// un validador autorizado puede disparar un cobro. Ver VIA_Operator.sol para el detalle.
    /// @param _from Wallet del pasajero a quien se le descuenta.
    /// @param _amount Monto a quemar, en la unidad minima del token.
    function burn(address _from, uint256 _amount) external onlyRole(BURNER_ROLE) {
        _burn(_from, _amount);
    }

    /// @dev Bloquea toda transferencia pasajero-a-pasajero. Solo dos movimientos pasan: mint
    /// (`from == address(0)`) y burn (`to == address(0)`). Esto es lo que hace a VIAN un vale de
    /// servicio y no una moneda — no se puede revender ni convertir de vuelta a efectivo.
    function _update(address from, address to, uint256 value) internal override {
        if (from != address(0) && to != address(0)) revert VIAN__Intransferible();
        super._update(from, to, value);
    }
}
