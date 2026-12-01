module("WeaponSword", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The sword (WEAPONS.list.Sword in init.lua, game object WeaponSword in global.scene, bought in Emma's shop).
--
-- Only a forwarder: the damage of every weapon is done by WeaponStick.lua (on the club), so the energy of the enemies, the line of sight
-- and the hit rules stay in one place. This script only hands the kinematic contact of the sword over, with the name of the weapon.
-- WeaponStick.lua ignores it while the sword is not in the hand (it hangs hidden at the hand then).
-- A further sword: copy this file (e.g. WeaponSword2.lua, module and table renamed) and change WEAPON_NAME to its entry in WEAPONS.
--
-- Attention: one weapon game object, one script file. Two game objects with the same script share its state (HasCommonScript), so the
-- weapons can not simply all use WeaponStick.lua.
---------------------------------------------------------------------------------------------------

WeaponSword = {};

local WEAPON_NAME = "Sword";

WeaponSword["connect"] = function(gameObject)
end

WeaponSword["disconnect"] = function()
end

-- OnKinematicContactFunctionName of the PhysicsActiveKinematicComponent in global.scene.
WeaponSword["onKinematicContact"] = function(otherGameObject)
    if (nil ~= _G.onWeaponKinematicContact) then
        _G.onWeaponKinematicContact(otherGameObject, WEAPON_NAME);
    end
end
