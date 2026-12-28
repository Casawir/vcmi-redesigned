--- First aid: heals a unit of the own side with the spell of the HEALER bonus.
--- Without a target, heals the unit that would get the most health back, as the first aid tent does on its own
local Base = require("battleAction/unitAction")
local Texts = require("damageEstimationTexts")
local Script = setmetatable({}, {__index = Base})
Script.__index = Script

local SPELL_LIKE_ATTACK = ENUM.SpellMode.spellLikeAttack

--- True if the healer can heal the unit with the spell. Otherwise, explains the reason through `problem`, if given
function Script:canHeal(battle, healer, spell, healed, problem)
	if healed:getSide() ~= healer:getSide() then
		self:addProblem(problem, "vcmi.battle.problem.healTargetNotOwnSide")
		return false
	end

	-- canCastAt accepts immune units, on which H3 lets spells be wasted, but first aid must not waste the turn of the tent
	local target = { { unit = healed, hex = healed:getPosition() } }
	if not battle:canCastAt(healer, spell, SPELL_LIKE_ATTACK, target, problem) or not battle:isReceptive(healer, spell, SPELL_LIKE_ATTACK, healed) then
		self:addProblem(problem, "vcmi.battle.problem.healTargetNotHealable")
		return false
	end
	return true
end

--- Unit that would get the most health back and that the healer can heal, or nil
function Script:findMostWounded(battle, healer, spell)
	local result = nil
	local mostRestored = 0
	local units = battle:getUnitsIf(function(unit) return unit:isAlive() end)
	for _, unit in ipairs(units) do
		local restored = battle:getFirstAidHealValue(healer, unit)
		if restored > mostRestored and self:canHeal(battle, healer, spell, unit, nil) then
			mostRestored = restored
			result = unit
		end
	end
	return result
end

function Script:isAvailable(battle, unit, option)
	return battle:getTacticDistance() == 0
end

function Script:preview(battle, option, context)
	if not context.legal then
		return { cursor = "combatBlocked" }
	end

	local target = battle:getUnitByPos(context.hoveredHex, true)
	local creature = target:getCreature()
	-- Apply first aid to the %s
	local text = { append = { "core.genrltxt.419" }, replaceStrings = { creature:getNameTextID(target:getCount()) }, steps = {} }

	local healthGain = battle:getFirstAidHealValue(context.actor, target)
	if healthGain > 0 then
		table.insert(text.steps, { raw = " (" })
		for _, step in ipairs(Texts.healthGain(healthGain, "vcmi.battleWindow.healValuePreview").steps) do
			table.insert(text.steps, step)
		end
		table.insert(text.steps, { raw = ")" })
	end

	return { cursor = "combatHeal", text = text }
end

function Script:buildTarget(battle, option, context)
	return { { hex = context.hoveredHex } }
end

function Script:validate(battle, action, problem)
	local unit = action.actor
	local spell = self:getTriggerSpell(action.bonuses)
	if not spell then
		self:addProblem(problem, "vcmi.battle.problem.cannotHeal")
		return false
	end

	if #action.target == 0 then
		return true
	end

	local healed = self:getDestinationUnit(battle, action.target[1])
	if not healed then
		self:addProblem(problem, "vcmi.battle.problem.healTargetNotUnit")
		return false
	end

	return self:canHeal(battle, unit, spell, healed, problem)
end

function Script:apply(env, battle, action)
	local unit = action.actor
	local spell = self:getTriggerSpell(action.bonuses)
	-- the level that the target check and the preview use, see CUnitState::getSpellSchoolLevel
	local subtype = action.bonuses:getBonus(1):getSubtype()
	local level = math.max(0, math.min(3, unit:getBonusesValue({ type = "HEALER", subtype = subtype })))

	if #action.target > 0 then
		local destination = action.target[1]
		env:castSpell(unit, spell, SPELL_LIKE_ATTACK, level, { { unit = self:getDestinationUnit(battle, destination), hex = destination.hex } })
		return
	end

	local healed = self:findMostWounded(battle, unit, spell)
	if healed then
		env:castSpell(unit, spell, SPELL_LIKE_ATTACK, level, { { unit = healed, hex = healed:getPosition() } })
	end
end

return Script
