local Base = require("spells/unitEffect")
local Script = setmetatable({}, {__index = Base})
Script.__index = Script

-- Damages a unit by the estimate of one melee strike of the caster, read the way HotA's Heat Stroke reads it
function Script:apply(mechanics, server, target)
	local battle = mechanics:getBattle()
	local caster = mechanics:getUnitCaster()
	for _, dest in ipairs(target) do
		if dest.unit then
			local estimation = battle:estimateAttack(caster, dest.unit, nil, false, false)
			server:damageUnit(battle, dest.unit, estimation.attack.damage.min)
		end
	end
end

return Script
