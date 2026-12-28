--- Long weapon attack: a LONG_WEAPON unit strikes the unit on the hovered hex over one free hex between them
local Base = require("battleAction/meleeAttack")
local Script = setmetatable({}, {__index = Base})
Script.__index = Script

--- A unit already next to the target gets the plain melee attack by default: the step back can draw an attack of opportunity.
--- The value is higher than that of the plain melee attack, so the long strike stays on the action button
function Script:getPriority(battle, option, unit, target)
	if target and battle:isMeleeAttackPossible(unit, target, unit:getPosition()) then
		return 8
	end
	return nil
end

function Script:findApproaches(battle, unit, hex)
	return battle:getLongWeaponApproaches(unit, hex)
end

function Script:canStrikeFrom(battle, attacker, defender, from)
	return battle:isLongWeaponAttack(attacker, defender, from)
end

--- The defender is out of reach of its own strike
function Script:allowsRetaliation(battle, attacker, defender)
	return false
end

return Script
