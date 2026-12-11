#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generates Kiln's catalog of the game's attributes (GameAttributes) from the game's own data.

    python3 tools/typegen/attributes.py extract --game <client dir> [--scan-guids] tools/typegen/data/attributes.json
    python3 tools/typegen/attributes.py emit tools/typegen/data/attributes.json managed/Kiln.Api/GameAttributes.g.cs
    python3 tools/typegen/attributes.py check --game <dir> [tools/typegen/data/attributes.json]   # a new game build
    python3 tools/typegen/attributes.py --check --game <dir>                                     # the same

`extract` reads a client install read-only (the exe for the reflection, the .kfc for the data):
  - keen::AttributeContainerResource: every attribute's id, debug name, group (= ECS component keen::ecs::<root>),
    slot, value type (sint32 / uint32 / float32) and formula;
  - the player template 1_Player (c3db66d6-...): each attribute's default on a player, and which groups a player has;
  - FbUiBundle.locatags.rpgTerms.attributes with the English loca table: the Attributes screen's labels;
  - GUIDs: an attribute's id is FNV-1a-32 over its GUID's 16 bytes (docs/re/abilities.md), and the game only ever hashes
    the reference (applyAttributeValue and the five other attribute natives call a pure FNV-1a on the 16 bytes, S
    0x41550 / C 0x2259f0 on 27235125 / 27234833). GUIDs found earlier are kept by id; --scan-guids scans the whole
    resource stream for 16-byte windows that hash to an id (slow: minutes). An attribute no data names gets a stand-in
    GUID (16 bytes with that FNV-1a), flagged as such: it works the same, since the engine reads nothing but the hash.
The curated part, which the game ties to ids in code (program network_player_attributes), is in this file: SCREEN (the
screen row and the NetworkPlayerAttributes field), DISPLAY (names for attributes with no screen label of their own) and
the format rules. `emit` writes the C# constants and the runtime table from the snapshot; `check` compares a game build
with the snapshot (new, gone, moved or retyped attributes, and the NetworkPlayerAttributes fields Kiln decodes) and exits
1 when the catalog needs a new extract.
"""
import argparse
import json
import re
import struct
import sys
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLAYER_TEMPLATE = "c3db66d6-89a5-4a6c-a8e3-d9a1f6009812"
SCHEMA = 1


def fnv1a(data, h=0x811C9DC5):
    for x in data:
        h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h


def fnv_text(s):
    return fnv1a(s.encode())


TYPES = {fnv_text(n): n for n in ("sint32", "uint32", "float32", "bool")}
OPS = ["Invalid", "Load0", "Load", "LoadRef", "Store", "Push", "Add", "Substract", "Multiply", "Divide", "Pow",
       "MulPercentage", "Clamp", "ScaleToNewMax", "Min", "Max", "Delay", "And", "Or", "Not", "NAnd", "Halt"]
BINARY = {"Add": "+", "Substract": "-", "Multiply": "*", "Divide": "/", "Pow": "^", "And": "&&", "Or": "||"}
NARGS = {"Clamp": 3, "ScaleToNewMax": 4, "Min": 2, "Max": 2, "MulPercentage": 2, "Delay": 2, "NAnd": 2, "Not": 1}


def formula(calc, names, vtype):
    """A slot's calculation (u32 commands op << 16 | arg) as an expression over slot names; None for none."""
    if not calc:
        return None
    stack, k = [], 0
    try:
        while k < len(calc):
            w = calc[k]
            op = OPS[w >> 16] if (w >> 16) < len(OPS) else f"op{w >> 16}"
            arg = w & 0xFFFF
            if op == "Load":
                stack.append(names[arg] if arg < len(names) else f"slot{arg}")
            elif op == "LoadRef":
                stack.append("&" + (names[arg] if arg < len(names) else f"slot{arg}"))
            elif op == "Load0":
                stack.append("0")
            elif op == "Push":
                # the next word is an integer constant, converted to the group's type by the engine (a float group's
                # Clamp(Movement_Mod, 0, 100) pushes 0x64, not the bits of 100.0)
                k += 1
                v = calc[k]
                stack.append(str(v) if vtype == "uint32" else str(struct.unpack("<i", struct.pack("<I", v))[0]))
            elif op in BINARY:
                b, a = stack.pop(), stack.pop()
                stack.append(f"({a} {BINARY[op]} {b})")
            elif op in NARGS:
                n = NARGS[op]
                args = stack[-n:]
                del stack[-n:]
                stack.append(f"{op}({', '.join(args)})")
            elif op in ("Store", "Halt"):
                pass
            else:
                stack.append(f"<{op}>")
            k += 1
    except (IndexError, struct.error):
        return "<unreadable>"
    if not stack:
        return None
    e = " ; ".join(stack)
    return e[1:-1] if len(stack) == 1 and e.startswith("(") and closing(e, 0) == len(e) - 1 else e


def closing(e, at):
    """The index of the parenthesis that closes the one at `at`."""
    depth = 0
    for i in range(at, len(e)):
        depth += {"(": 1, ")": -1}.get(e[i], 0)
        if depth == 0:
            return i
    return -1


# ------------------------------------------------------------------------------------------------- curated ----
# name -> (screen row: FbUiLocaAttributes field, keen::ecs::NetworkPlayerAttributes field, how the field holds it).
# The rows come from program network_player_attributes (C 0x27cbe0, S 0x8d2f0 on 27234833 / 27235125): "u16" a value
# clamped to 0..65535, "u8" clamped to 0..255, "enc" u16 round(clamp(x, 0, 655) * 100), "f32" as is, "regen"
# round(recharge * <group>RechargeMod), "armor" round(points * Armor_<kind>_Mod). Docs: docs/kiln/services/attributes.md.
SCREEN = {
    "Health": ("health", "health", "u16"), "Health_Max": ("health", "healthMax", "u16"),
    "Health_Recharge": ("healthRegeneration", "healthReg", "regen"),
    "Health_RechargeTimeout": ("healthRegenerationDelay", "healthRegDelay", "u16"),
    "Stamina": ("stamina", "stamina", "u16"), "Stamina_Max": ("stamina", "staminaMax", "u16"),
    "Stamina_Recharge": ("staminaRegeneration", "staminaReg", "regen"),
    "Stamina_RechargeTimeout": ("staminaRegenerationDelay", "staminaRegDelay", "u16"),
    "Mana": ("mana", "mana", "u16"), "Mana_Max": ("mana", "manaMax", "u16"),
    "Mana_Recharge": ("manaRegeneration", "manaReg", "regen"),
    "Mana_RechargeTimeout": ("manaRegenerationDelay", "manaRegDelay", "u16"),
    "BodyHeat": ("bodyHeat", "bodyHeat", "u16"), "BodyHeat_Max": ("bodyHeat", "bodyHeatMax", "u16"),
    "BodyHeat_Recharge": ("bodyHeatRegeneration", "bodyHeatReg", "u16"),
    "BodyHeat_RechargeTimeout": ("bodyHeatRegenerationDelay", "bodyHeatRegDelay", "u16"),
    "Oxygen": ("oxygen", "oxygen", "u16"), "Oxygen_Max": ("oxygen", "oxygenMax", "u16"),
    "Oxygen_MaxSubstract": ("oxygen", "oxygenMaxSubtract", "u16"),
    "FogResistance": ("fogResistanceDuration", "fogResistance", "u16"),
    "FogResistance_Max": ("fogResistanceDurationMax", "fogResistanceMax", "u16"),
    "FogResistance_MaxSubstract": ("fogResistanceDuration", "fogResistanceMaxSubtract", "u16"),
    "SpecialAbility": (None, "specialAbility", "u16"), "SpecialAbility_Max": (None, "specialAbilityMax", "u16"),
    "Level": (None, "level", "u16"), "Experience": (None, "experience", "u16"),
    "Experience_Required": (None, "experienceRequired", "u16"),
    "Comfort": ("restedDurationBonus", "comfortLevel", "u8"),
    "Strength": ("strength", "baseAttributes.strength", "u8"), "Dexterity": ("dexterity", "baseAttributes.dexterity", "u8"),
    "Intelligence": ("intelligence", "baseAttributes.intelligence", "u8"),
    "Constitution": ("constitution", "baseAttributes.constitution", "u8"),
    "Endurance": ("endurance", "baseAttributes.endurance", "u8"), "Spirit": ("spirit", "baseAttributes.spirit", "u8"),
    "Movement_Run": ("baseMovementSpeed", "movementNormal", "f32"),
    "Movement_Sprint": ("sprintMovementSpeed", "movementSprint", "f32"),
    "Movement_Sneak": ("sneakMovementSpeed", "movementSneak", "f32"),
    "Movement_SwimRun": ("swimMovementSpeed", "movementSwim", "f32"),
    "Revive_Delay": ("reviveDuration", "reviveDuration", "f32"),
    "Revive_Healing_Percentage": ("reviveHealth", "reviveHealth", "f32"),
    "CritChance": ("offenseCritChance", "critChance", "f32"),
    "CritChance_Adder_Melee": ("critChanceMelee", "critChanceMelee", "f32"),
    "CritChance_Adder_Ranged": ("critChanceRanged", "critChanceRanged", "f32"),
    "CritChance_Adder_Magic": ("critChanceMagical", "critChanceMagic", "f32"),
    "CritDamageMod": ("offenseCritical", "critDamageMod", "enc"),
    "DamageMod": (None, "damageMod", "enc"),
    "MeleeDamageMod": ("damageMelee", "meleeDamageMod", "enc"),
    "RangedDamageMod": ("damageRanged", "rangedDamageMod", "enc"),
    "MagicDamageMod": ("damageSpell", "magicDamageMod", "enc"),
    "DamageModSneak": ("sneakAttack", "damageModSneak", "enc"),
    "DamageModMerciless": ("mercilessAttack", "damageModMerciless", "enc"),
    "DamageModBackstab": ("offenseBackstab", "damageModBackstab", "enc"),
    "DamageModSkillShot": ("skillShotDamage", "damageModSkillshot", "enc"),
    "WeaponCategoryDamageMod_Staff": ("staffDamage", "staffDamage", "enc"),
    "WeaponCategoryDamageMod_Wand": ("wandDamage", "wandDamage", "enc"),
    "WeaponCategoryDamageMod_Single": ("oneHandDamage", "oneHandedDamage", "enc"),
    "WeaponCategoryDamageMod_TwoHand": ("twoHandDamage", "twoHandedDamage", "enc"),
    "WeaponCategoryDamageMod_Bow": ("bowDamage", "bowDamage", "enc"),
    "WeaponCategoryDamageMod_Dagger": ("daggerDamage", "daggerDamage", "enc"),
    "WeaponCategoryDamageMod_Throwable": ("throwableDamage", "throwableDamage", "enc"),
    "WeaponCategoryDamageMod_Unarmed": ("unarmedDamage", "unarmedDamage", "enc"),
    "WeaponCategoryDamageMod_GreatSword": ("twoHandedGreatswordDamage", "twoHandedGreatswordDamage", "enc"),
    "MagicDamageMod_Magical_Fire": ("magicDamageFire", "magicDamageFire", "enc"),
    "MagicDamageMod_Magical_Ice": ("magicDamageIce", "magicDamageIce", "enc"),
    "MagicDamageMod_Magical_Lightning": ("magicDamageLightning", "magicDamageLightning", "enc"),
    "MagicDamageMod_Magical_Fog": ("magicDamageFog", "magicDamageFog", "enc"),
    "MeleeDamageMod_Physical_Blunt": ("magicDamageBlunt", "meleeDamageBlunt", "enc"),
    "MeleeDamageMod_Physical_Cut": ("magicDamageCut", "meleeDamageCut", "enc"),
    "MeleeDamageMod_Physical_Pierce": ("magicDamagePierce", "meleeDamagePierce", "enc"),
    "DamageModAgainst_Mage": ("foeMagicalDamage", "magicalFoeDamage", "enc"),
    "DamageModAgainst_Melee": ("foeMeleeDamage", "meleeFoeDamage", "enc"),
    "DamageModAgainst_Ranged": ("foeRangedDamage", "rangedFoeDamage", "enc"),
    "DamageModAgainst_Flying": ("foeFlyingDamage", "flyingFoeDamage", "enc"),
    "DamageModAgainst_Faction_Skeleton": ("foeSkeletonDamage", "skeletonFoeDamage", "enc"),
    "DamageModAgainst_Faction_Drak": ("foeDrakDamage", "drakFoeDamage", "enc"),
    "DamageModAgainst_Faction_Fogger": ("foeFellDamage", "foggerFoeDamage", "enc"),
    "DamageModAgainst_Faction_Vukah": ("foeVukahDamage", "vukahFoeDamage", "enc"),
    "DamageModAgainst_Faction_Scavenger": ("foeScavengerDamage", "scavengerFoeDamage", "enc"),
    "DamageModAgainst_Faction_Wildlife_Wildbeast": ("foeWildlifeDamage", "wildbeastFoeDamage", "enc"),
    "DamageModAgainst_Faction_Ancients": (None, "ancientsFoeDamage", "enc"),
    "HealingMod": ("healing", "healing", "enc"),
    "ParryProficiency": ("parryAttribute", "parryProficiency", "enc"),
    "Block": ("blockAttribute", None, None),
    "ManaCostMod": (None, "manaCostMod", "enc"),
    "FreezingResistance": ("freezeResistance", "freezingResistance", "u16"),
    "WetDurationReduction": ("wetDurationReduction", "wetDurationReduction", "u16"),
    "ArmorPoints_Physical": ("protectionPhysical", "armorAttributes.physicalArmor", "armor"),
    "ArmorPoints_Magical": ("protectionMagical", "armorAttributes.magicalArmor", "armor"),
    "ArmorPoints_Cut": ("resistancePhysicalCut", "armorAttributes.cutArmor", "u16"),
    "ArmorPoints_Pierce": ("resistancePhysicalPierce", "armorAttributes.pierceArmor", "u16"),
    "ArmorPoints_Blunt": ("resistancePhysicalBlunt", "armorAttributes.bluntArmor", "u16"),
    "ArmorPoints_Fire": ("resistanceMagicalFire", "armorAttributes.fireArmor", "u16"),
    "ArmorPoints_Ice": ("resistanceMagicalIce", "armorAttributes.iceArmor", "u16"),
    "ArmorPoints_Fog": ("resistanceMagicalFog", "armorAttributes.fogArmor", "u16"),
    "ArmorPoints_Lightning": ("resistanceMagicalLightning", "armorAttributes.lightningArmor", "u16"),
    "Armor_Physical_Blowthrough": (None, "armorAttributes.physicalBlowthrough", "f32"),
    "Armor_Magical_Blowthrough": (None, "armorAttributes.magicalBlowthrough", "f32"),
    "DamageSusceptibility_Physical": ("resistancePhysical", "physicalBaseSusceptibility", "enc"),
    "DamageSusceptibility_Magical_Base": ("resistanceMagical", "magicalBaseSusceptibility", "enc"),
    "DamageSusceptibility_Cut": (None, "cutSusceptibility", "enc"),
    "DamageSusceptibility_Pierce": (None, "pierceSusceptibility", "enc"),
    "DamageSusceptibility_Blunt": (None, "bluntSusceptibility", "enc"),
    "DamageSusceptibility_Fire": (None, "fireSusceptibility", "enc"),
    "DamageSusceptibility_Ice": (None, "iceSusceptibility", "enc"),
    "DamageSusceptibility_Lightning": (None, "lightningSusceptibility", "enc"),
    "DamageSusceptibility_Poison": ("poisonSusceptibility", "poisonSusceptibility", "enc"),
    "DamageSusceptibility_Fog": ("shroudSusceptibility", "shroudSusceptibility", "enc"),
}

# The attributes whose name is the screen row's label (the row's main value). Others on the same row get DISPLAY names.
# Not ArmorPoints_Physical / _Magical: their rows' labels ("Physical Protection") head armour and resistance together, and the
# game's own tooltip calls the points "Physical Armor"; nor the "+ Cutting" rows, whose label names no attribute alone.
SCREEN_LABEL_OWNERS = {
    "Health", "Stamina", "Mana", "BodyHeat", "Oxygen", "FogResistance", "Strength", "Dexterity", "Intelligence",
    "Constitution", "Endurance", "Spirit", "Health_Recharge", "Health_RechargeTimeout", "Stamina_Recharge",
    "Stamina_RechargeTimeout", "Mana_Recharge", "Mana_RechargeTimeout", "BodyHeat_Recharge", "BodyHeat_RechargeTimeout",
    "Movement_Run", "Revive_Delay", "Revive_Healing_Percentage", "CritChance", "CritChance_Adder_Melee",
    "CritChance_Adder_Ranged", "CritChance_Adder_Magic", "CritDamageMod", "MeleeDamageMod", "RangedDamageMod",
    "MagicDamageMod", "DamageModSneak", "DamageModMerciless", "DamageModBackstab", "DamageModSkillShot",
    "WeaponCategoryDamageMod_Staff", "WeaponCategoryDamageMod_Wand", "WeaponCategoryDamageMod_Single",
    "WeaponCategoryDamageMod_TwoHand", "WeaponCategoryDamageMod_Bow", "WeaponCategoryDamageMod_Dagger",
    "WeaponCategoryDamageMod_Throwable", "WeaponCategoryDamageMod_Unarmed", "WeaponCategoryDamageMod_GreatSword",
    "MagicDamageMod_Magical_Fire", "MagicDamageMod_Magical_Ice", "MagicDamageMod_Magical_Lightning",
    "MagicDamageMod_Magical_Fog", "MeleeDamageMod_Physical_Blunt", "MeleeDamageMod_Physical_Cut",
    "MeleeDamageMod_Physical_Pierce", "DamageModAgainst_Mage", "DamageModAgainst_Melee", "DamageModAgainst_Ranged",
    "DamageModAgainst_Flying", "DamageModAgainst_Faction_Skeleton", "DamageModAgainst_Faction_Drak",
    "DamageModAgainst_Faction_Fogger", "DamageModAgainst_Faction_Vukah", "DamageModAgainst_Faction_Scavenger",
    "DamageModAgainst_Faction_Wildlife_Wildbeast", "HealingMod", "ParryProficiency", "Block", "FreezingResistance",
    "WetDurationReduction", "DamageSusceptibility_Physical",
    "DamageSusceptibility_Magical_Base", "DamageSusceptibility_Poison", "DamageSusceptibility_Fog",
}

# Names for attributes the screen does not label itself. Players' words where the game has them ("Shroud", "Fell",
# "Hollow", "Shock", "Flame blessed"); the rest is FromDebugName-style.
DISPLAY = {
    "Health_Max": "Maximum Health", "Health_Max_Base": "Maximum Health (Base)", "Health_Max_Adder": "Maximum Health Bonus",
    "Health_Min": "Minimum Health", "Health_RechargeRampup": "Health Regeneration Ramp-Up",
    "Stamina_Max": "Maximum Stamina", "Stamina_Max_Base": "Maximum Stamina (Base)",
    "Stamina_Max_Adder": "Maximum Stamina Bonus", "Stamina_Min": "Minimum Stamina",
    "Stamina_RechargeRampup": "Stamina Regeneration Ramp-Up",
    "Mana_Max": "Maximum Mana", "Mana_Max_Base": "Maximum Mana (Base)", "Mana_Max_Adder": "Maximum Mana Bonus",
    "Mana_Min": "Minimum Mana", "Mana_RechargeRampup": "Mana Regeneration Ramp-Up",
    "BodyHeat_Max": "Maximum Body Heat", "BodyHeat_Max_Base": "Maximum Body Heat (Base)",
    "BodyHeat_Max_Adder": "Maximum Body Heat Bonus", "BodyHeat_Min": "Minimum Body Heat",
    "BodyHeat_RechargeRampup": "Body Heat Regeneration Ramp-Up",
    "Oxygen_Max": "Maximum Oxygen", "Oxygen_MaxBase": "Maximum Oxygen (Base)", "Oxygen_MaxAdder": "Maximum Oxygen Bonus",
    "Oxygen_MaxSubstract": "Maximum Oxygen Reduction", "Oxygen_Min": "Minimum Oxygen",
    "FogResistance_Max": "Maximum Time in the Shroud", "FogResistance_MaxAdder": "Time in the Shroud Bonus",
    "FogResistance_MaxFlameBase": "Time in the Shroud (Flame Level)",
    "FogResistance_MaxSubstract": "Time in the Shroud Reduction", "FogResistance_Min": "Minimum Time in the Shroud",
    "SpecialAbility": "Special Ability Charge", "SpecialAbility_Max": "Maximum Special Ability Charge",
    "Level": "Level", "Level_Max": "Maximum Level", "Experience": "Experience", "Experiance_Gain": "Experience Gain",
    "Experience_Required": "Experience Required", "Comfort": "Comfort",
    "Strength_Base": "Strength (Personal)", "Strength_Flame_Base": "Strength (Flame Blessed)",
    "Dexterity_Base": "Dexterity (Personal)", "Dexterity_Flame_Base": "Dexterity (Flame Blessed)",
    "Intelligence_Base": "Intelligence (Personal)", "Intelligence_Flame_Base": "Intelligence (Flame Blessed)",
    "Constitution_Base": "Constitution (Personal)", "Constitution_Flame_Base": "Constitution (Flame Blessed)",
    "Endurance_Base": "Endurance (Personal)", "Endurance_Flame_Base": "Endurance (Flame Blessed)",
    "Spirit_Base": "Spirit (Personal)", "Spirit_Flame_Base": "Spirit (Flame Blessed)",
    "Movement_Sprint": "Sprint Speed", "Movement_Sneak": "Sneak Speed", "Movement_SwimRun": "Swim Speed",
    "Movement_Mod": "Movement Speed", "Movement_Walk": "Walk Speed", "Movement_Combat": "Combat Movement Speed",
    "Movement_SwimSprint": "Swim Sprint Speed", "Movement_DiveRun": "Dive Speed", "Movement_DiveSprint": "Dive Sprint Speed",
    "Movement_Swim_Mod": "Swim Speed Modifier", "Movement_SwimDive_Sprint_Mod": "Swim and Dive Sprint Modifier",
    "Movement_PushbackMod": "Pushback Modifier", "Movement_RotationMod": "Turn Speed Modifier",
    "CritChance_Base": "Critical Strike Chance (Base)", "CritChance_Adder": "Critical Strike Chance Bonus",
    "CritChance_Multiplier": "Critical Strike Chance Multiplier", "CritChance_Max": "Maximum Critical Strike Chance",
    "CritChance_Adder_Vs_Soaked": "Critical Strike Chance against Soaked",
    "CritDamageMod_Base": "Critical Strike Damage (Base)", "CritDamageMod_Adder": "Critical Strike Damage Bonus",
    "CritDamageMod_Multiplier": "Critical Strike Damage Multiplier",
    "CritDamageMod_Vs_Soaked": "Critical Strike Damage against Soaked",
    "DamageMod": "Damage", "DamageModBackstab_Adder": "Backstab Damage Bonus",
    "DamageModBackstab_Base": "Backstab Damage (Base)", "DamageModBackstab_Multiplier": "Backstab Damage Multiplier",
    "DamageModSneak_Adder": "Sneak Attack Damage Bonus", "DamageModSneak_Base": "Sneak Attack Damage (Base)",
    "DamageModSneak_Multiplier": "Sneak Attack Damage Multiplier",
    "DamageModMerciless_Adder": "Merciless Attack Damage Bonus", "DamageModMerciless_Base": "Merciless Attack Damage (Base)",
    "DamageModMerciless_Multiplier": "Merciless Attack Damage Multiplier",
    "DamageModSkillShot_Adder": "Skillshot Damage Bonus", "DamageModSkillShot_Base": "Skillshot Damage (Base)",
    "DamageModSkillShot_Multiplier": "Skillshot Damage Multiplier",
    "DamageModAgainst_Faction_Ancients": "Damage against Ancients",
    "HealingMod_Adder": "Healing Bonus", "HealingMod_Base": "Healing (Base)", "HealingMod_Multiplier": "Healing Multiplier",
    "ParryProficiency_Base": "Parry Power (Base)", "ParryProficiency_Multiplier": "Parry Power Multiplier",
    "ParryProficiency_Adder": "Parry Power Bonus",
    "FreezingResistance_Base": "Frost Resistance (Base)", "FreezingResistance_Heat_Source": "Frost Resistance from Heat",
    "ManaCostMod": "Mana Cost", "StaminaRechargeMod": "Stamina Regeneration Rate",
    "HealthRechargeMod": "Health Regeneration Rate", "ManaRechargeMod": "Mana Regeneration Rate",
    "ArmorPoints_Physical_Base": "Physical Armor (Base)", "ArmorPoints_Physical_Adder": "Physical Armor Bonus",
    "ArmorPoints_Magical_Base": "Magical Armor (Base)", "ArmorPoints_Magical_Adder": "Magical Armor Bonus",
    "Armor_Physical_Mod": "Physical Armor Multiplier", "Armor_Magical_Mod": "Magical Armor Multiplier",
    "Armor_Physical_Blowthrough": "Physical Armor Blowthrough", "Armor_Magical_Blowthrough": "Magical Armor Blowthrough",
    "DamageSusceptibility_Magical_Adder": "Magical Damage Taken Bonus",
    "DamageSusceptibility_Magical_Multiplier": "Magical Damage Taken Multiplier", "DamageSusceptibility": "Damage Taken",
    "RangedCombat_Arrow_ChargeDurationMod": "Bow Draw Time", "RangedCombat_Arrow_FireDurationMod": "Bow Fire Time",
    "RangedCombat_Spell_ChargeDurationMod": "Spell Charge Time", "RangedCombat_Spell_FireDurationMod": "Spell Fire Time",
    "StaminaDamageMod": "Stagger", "StaminaDamageMod_Melee": "Melee Stagger", "StaminaDamageMod_Range": "Ranged Stagger",
    "StaminaDamageMod_Magic": "Magic Stagger",
    "StaminaDepletionMod_Sprint": "Stamina Use Sprinting", "StaminaDepletionMod_Glider": "Stamina Use Gliding",
    "StaminaDepletionMod_Climb": "Stamina Use Climbing", "StaminaDepletionMod_SwimDive_Sprint": "Stamina Use Swim Sprinting",
    "StaminaDepletionMod": "Stamina Use",
    "Rested_MinDuration": "Rested Duration Bonus", "Rested_DurationMod": "Rested Duration Multiplier",
    "Revive_Delay_Base": "Revive Duration (Base)", "Revive_Delay_Mod": "Revive Duration Multiplier",
    "Revive_Delay_Min": "Minimum Revive Duration",
    "AllyAggroMultiplier": "Ally Aggro Multiplier", "EnemyTargetSelectionBonus": "Enemy Target Selection Bonus",
    "MaxTotemCount": "Maximum Totems", "MaxSkeletonSpellCount": "Maximum Summoned Skeletons",
    "ToolDamageMod_Wood": "Tool Damage to Wood", "ToolDamageMod_Metal": "Tool Damage to Metal",
    "ToolDamageMod_Stone": "Tool Damage to Stone",
    "ArmorPoints_Physical": "Physical Armor", "ArmorPoints_Magical": "Magical Armor",
    "DamageSusceptibility_Magical": "Magical Resistance (Effective)",
    "DamageMod_Base": "Damage (Base)", "DamageMod_Multiplier": "Damage Multiplier", "DamageMod_Adder": "Damage Bonus",
    "DamageModAgainst": "Damage Against",
    "Movement_Custom": "Custom Movement Speed", "Movement_Patrol": "Patrol Speed", "Movement_Flee": "Flee Speed",
}

# Players' words for the game's element and damage-type names (the screen's "+ Cutting", "Shock", "Shroud").
ELEMENTS = {"Cut": "Cutting", "Pierce": "Piercing", "Blunt": "Blunt", "Fire": "Fire", "Ice": "Ice", "Fog": "Shroud",
            "Lightning": "Shock"}
for _k, _w in ELEMENTS.items():
    # armour points by type: the screen's "+ Cutting" under "Armor"
    DISPLAY.setdefault(f"ArmorPoints_{_k}", f"{_w} Armor")
    DISPLAY.setdefault(f"ArmorPoints_{_k}_Base", f"{_w} Armor (Base)")
    DISPLAY.setdefault(f"ArmorPoints_{_k}_Adder", f"{_w} Armor Bonus")
    # resistances: a DamageSusceptibility shows as the resistance (AttributeFormat.Susceptibility), named as the game's item
    # rows name it ("Cutting Resistance"), like the screen-labelled Physical, Poison and Shroud ones
    DISPLAY[f"DamageSusceptibility_{_k}"] = f"{_w} Resistance"
    # damage of one type with one attack kind: the screen labels Melee's physical and Magic's elemental slots only
    for _kind in ("Melee", "Ranged", "Magic"):
        _side = "Physical" if _k in ("Cut", "Pierce", "Blunt") else "Magical"
        DISPLAY.setdefault(f"{_kind}DamageMod_{_side}_{_k}", f"{_kind} {_w} Damage")
for _k in ("Wood", "Stone", "Metal", "Explosion"):
    DISPLAY[f"DamageSusceptibility_{_k}"] = f"{_k} Resistance"
DISPLAY["DamageSusceptibility_SkillShot"] = "Skillshot Resistance"

WORDS = {"Max": "Maximum", "Min": "Minimum", "Adder": "Bonus", "Substract": "Reduction", "Mod": "Modifier",
         "Rampup": "Ramp-Up", "Fog": "Shroud", "Lightning": "Shock", "Vs": "against", "Recharge": "Regeneration"}


def humanize(name):
    """A readable name from a debug name, in the curated names' shape: "Threat_Pool0_Decline" is "Threat Pool 0 Decline",
    "Durability_Max" "Maximum Durability", "FishingEndurance_Base" "Fishing Endurance (Base)"."""
    parts = name.split("_")
    head, tail = "", ""
    if len(parts) > 1 and parts[-1] == "Base":
        parts, tail = parts[:-1], " (Base)"
    elif len(parts) > 1 and parts[-1] in ("Max", "Min"):
        parts, head = parts[:-1], WORDS[parts[-1]] + " "
    out = []
    for part in parts:
        for w in re.findall(r"[A-Z]{2,}(?=[A-Z][a-z]|\d|$)|[A-Z]?[a-z]+|[A-Z]+|\d+", part):
            out.append(WORDS.get(w, w))
    return (head + " ".join(out) + tail) if out else name


# The format: what a value means, which decides how it shows (C# AttributeFormat). See fmt().
FORMAT = {
    "Comfort": "Points", "Level": "Points", "Level_Max": "Points", "Block": "Points",
    "Revive_Delay": "Seconds", "Revive_Delay_Base": "Seconds", "Revive_Delay_Min": "Seconds",
    "Revive_Healing_Percentage": "Percent", "Rested_MinDuration": "Number",
    "Armor_Physical_Blowthrough": "Percent", "Armor_Magical_Blowthrough": "Percent",
    "ParryProficiency": "Percent", "ParryProficiency_Base": "Number", "ParryProficiency_Adder": "Number",
    "CritDamageMod": "Percent", "CritDamageMod_Base": "Percent", "CritDamageMod_Vs_Soaked": "Share",
    "DamageModSneak_Base": "Multiplier", "DamageModMerciless_Base": "Multiplier",
    "Threat": "Number", "ThreatBonus": "Number", "AllyAggroMultiplier": "Number", "EnemyTargetSelectionBonus": "Number",
    "Movement": "Number", "DamageMod": "Multiplier", "Armor": "Number", "RangedCombat": "Number", "Revive": "Number",
    "DamageSusceptibility": "Number", "DamageModAgainst": "Number", "WeaponCategoryDamageMod": "Number",
    "ToolDamageMod": "Number", "Rested": "Number",
    "StaminaDamageMod_Melee": "Share", "StaminaDamageMod_Range": "Share", "StaminaDamageMod_Magic": "Share",
    "FishingEndurance_Base": "Number", "FishingStrength_Base": "Number", "FishingEndurance": "Number",
    "FishingStrength": "Number",
}


def fmt(name, vtype, root, default):
    """AttributeFormat name of one attribute: overrides, then rules by name and type."""
    if name in FORMAT:
        return FORMAT[name]
    if root.startswith("Threat"):
        return "Number"
    if vtype in ("sint32", "uint32"):
        if name.endswith(("_RechargeTimeout", "_RechargeRampup")):
            return "Milliseconds"
        if root in ("FogResistance", "Oxygen", "WetDurationReduction"):
            return "Seconds"
        return "Points"
    if root == "Movement":
        return "Multiplier" if name.endswith("Mod") else "MetersPerSecond"
    if root == "CritChance":
        return "Multiplier" if name.endswith("_Multiplier") else "Percent"
    if root == "DamageSusceptibility":
        if name.endswith("_Adder"):
            return "Share"
        return "Multiplier" if name.endswith("_Multiplier") else "Susceptibility"
    if name.endswith("_Adder") or name.endswith("Adder"):
        return "Share"
    if name.endswith("_Multiplier") or name.endswith("Mod") or "DamageMod" in name or "Mod_" in name:
        return "Multiplier"
    if name.endswith("_Base") and default in (1, 1.0):
        return "Multiplier"
    if default in (1, 1.0):
        return "Multiplier"
    return "Number"


def ident(name):
    s = re.sub(r"[^A-Za-z0-9_]", "_", name)
    return "_" + s if s[:1].isdigit() else s


# ------------------------------------------------------------------------------------------------ stand-ins ----
PRIME, INVERSE = 0x01000193, 0x359C449B


def stand_in_guid(attr_id):
    """16 bytes whose FNV-1a-32 is attr_id (a GUID the game's data never names): 12 fixed bytes, then the last four by
    meeting in the middle (each FNV-1a step can be undone with the prime's inverse). Deterministic."""
    for salt in range(255):
        b = bytearray((0x4B + i * 7 + salt) & 0xFF for i in range(12))
        # mark it: version nibble 0 and the RFC variant bits cleared, so it can never be a real (v4) GUID of the game
        b[7] &= 0x0F
        b[8] &= 0x3F
        a = fnv1a(b)
        forward = {}
        for x in range(65536):
            h = (((a ^ (x & 0xFF)) * PRIME) & 0xFFFFFFFF ^ (x >> 8)) * PRIME & 0xFFFFFFFF
            forward[h] = x
        for y in range(65536):
            back = ((((attr_id * INVERSE) & 0xFFFFFFFF) ^ (y >> 8)) * INVERSE & 0xFFFFFFFF) ^ (y & 0xFF)
            x = forward.get(back)
            if x is None:
                continue
            full = bytes(b) + bytes((x & 0xFF, x >> 8, y & 0xFF, y >> 8))
            if fnv1a(full) == attr_id:
                return str(uuid.UUID(bytes_le=full))
    raise ValueError(f"no 16 bytes hash to 0x{attr_id:08x}")


# --------------------------------------------------------------------------------------------- game reading ----
def open_game(game, exe=None):
    sys.path.insert(0, str(ROOT / "tools" / "kfc"))
    from kfc.archive import Kfc  # noqa: E402
    from kfc.blob import Decoder  # noqa: E402
    from kfc.refl import TypeDb  # noqa: E402
    g = Path(game)
    exe = Path(exe) if exe else next((p for p in (g / "enshrouded.exe", g / "enshrouded_server.exe") if p.exists()), None)
    if exe is None:
        sys.exit(f"attributes: no enshrouded.exe in {g}: pass --exe")
    types = TypeDb.from_exe(exe)
    return types, Kfc(g), Decoder(types), exe


def read_container(types, k, dec):
    t = types.get("keen::AttributeContainerResource")
    keys = k.resources_of_type(t["hash"])
    if not keys:
        sys.exit("attributes: the game has no keen::AttributeContainerResource")
    v = dec.decode(t, k.read(keys[0]))
    groups = []
    for gi, a in enumerate(v["attributes"]):
        vtype = TYPES.get(a["type"]["value"], f"0x{a['type']['value']:08x}")
        names = list(a["debugNames"])
        ids = [i["value"] for i in a["ids"]]
        calcs = [s.get("calculation") or [] for s in a["structure"]]
        groups.append({"index": gi, "root": names[0], "type": vtype, "names": names, "ids": ids,
                       "formulas": [formula(c, names, vtype) for c in calcs] + [None] * (len(names) - len(calcs))})
    return groups


def read_player_defaults(types, k, dec):
    t = types.get("keen::ecs::TemplateResource")
    want = uuid.UUID(PLAYER_TEMPLATE).bytes_le
    for key in k.resources_of_type(t["hash"]):
        if bytes(key[0]) != want or key[2] != 0:
            continue
        out = {}
        for c in dec.decode(t, k.read(key)).get("components") or []:
            ty = (c or {}).get("$type", "")
            val = (c or {}).get("value") or {}
            if ty.startswith("keen::ecs::") and isinstance(val, dict) and "dataStorage" in val:
                out[ty[len("keen::ecs::"):]] = list(val["dataStorage"])
        return out
    return {}


def read_labels(types, k, dec):
    """{screen row: (English label, label loca tag id)} from FbUiBundle.locatags.rpgTerms.attributes."""
    from kfc.archive import ContentHash  # noqa: E402
    from kfc.mapmarkers import loca_table, tag_id  # noqa: E402
    lk = k.resources_of_type(fnv_text("keen::LocaTagCollectionResource"))
    if not lk:
        return {}
    coll = dec.decode("keen::LocaTagCollectionResource", k.read(lk[0]))
    lang = next((x for x in coll["languages"] if "nglish" in str(x["language"]) or str(x["language"]).lower().startswith("en")), None)
    if lang is None:
        return {}
    h = lang["data"]["hash"]
    loca = loca_table(k.read_content(ContentHash(h["size"], h["hash0"], h["hash1"], h["hash2"])))
    t = types.get("keen::FbUiBundle")
    keys = k.resources_of_type(t["hash"])
    if not keys:
        return {}
    attrs = dec.decode(t, k.read(keys[0]))["locatags"]["rpgTerms"]["attributes"]
    out = {}
    for field, val in attrs.items():
        if isinstance(val, dict) and "displayInfo" in val:
            label = val["displayInfo"]["label"]
            if isinstance(label, dict):
                label = label.get("value") or label.get("id") or next(iter(label.values()), None)
            tag = tag_id(label) if isinstance(label, str) else 0
            text = (loca.get(tag) or "").strip() if tag else ""
            if text:
                out[field] = (text, tag)
    return out


def scan_guids(k, ids):
    """{id: guid} for every 16-byte window of the resource stream whose FNV-1a is one of `ids` (v4 GUIDs only); the GUID
    seen most often wins."""
    import collections
    import numpy as np
    idarr = np.array(sorted(ids), dtype=np.uint32)
    hits = collections.defaultdict(collections.Counter)
    carry = b""
    for ci, ch in enumerate(k.chunks):
        if ch[4] == 0:
            continue
        buf = carry + k._chunk(ci)
        a = np.frombuffer(buf, dtype=np.uint8).astype(np.uint32)
        n = len(buf) - 15
        if n > 0:
            h = np.full(n, 0x811C9DC5, dtype=np.uint32)
            for j in range(16):
                h ^= a[j:j + n]
                h *= np.uint32(PRIME)
            for p in np.nonzero(np.isin(h, idarr))[0]:
                u = uuid.UUID(bytes_le=bytes(buf[p:p + 16]))
                if u.version == 4 and u.variant == uuid.RFC_4122:
                    hits[int(h[p])][str(u)] += 1
        carry = buf[-15:]
    return {i: c.most_common(1)[0][0] for i, c in hits.items()}


def game_info(k, game):
    info = {"kfcVersion": k.version, "data": k.version.split("|")[0]}
    for acf in Path(game).resolve().parents:
        m = acf / "appmanifest_1203620.acf"
        if m.exists():
            b = re.search(r'"buildid"\s+"(\d+)"', m.read_text(errors="replace"))
            if b:
                info["steamBuild"] = b.group(1)
            break
    return info


def build(groups, defaults, labels, guids, game):
    """The snapshot: one record per attribute, in container order."""
    attrs = []
    for g in groups:
        on_player = g["root"] in defaults
        dv = defaults.get(g["root"], [])
        for slot, (name, aid) in enumerate(zip(g["names"], g["ids"])):
            screen = SCREEN.get(name)
            row = screen[0] if screen else None
            default = dv[slot] if slot < len(dv) else None
            if isinstance(default, float):
                default = float(f"{default:.6g}")
            label, tag, source = None, 0, "derived"
            if name in SCREEN_LABEL_OWNERS and row in labels:
                label, tag = labels[row]
                source = "screen"
            elif name in DISPLAY:
                label, source = DISPLAY[name], "curated"
            else:
                label = humanize(name)
            guid = guids.get(aid)
            attrs.append({
                "id": f"0x{aid:08x}", "name": name, "displayName": label, "displayNameSource": source,
                "labelTag": f"0x{tag:08x}" if tag else None, "group": g["root"], "slot": slot, "type": g["type"],
                "format": fmt(name, g["type"], g["root"], default), "formula": g["formulas"][slot],
                "playerDefault": default if on_player else None, "onPlayer": on_player,
                "guid": guid or stand_in_guid(aid), "guidStandIn": guid is None,
                "screenRow": row, "screenField": screen[1] if screen else None, "screenEncoding": screen[2] if screen else None,
            })
    return {"kind": "kiln.attributes", "schema": SCHEMA, "game": game, "groups": len(groups), "attributes": attrs}


def cmd_extract(a):
    types, k, dec, exe = open_game(a.game, a.exe)
    groups = read_container(types, k, dec)
    defaults = read_player_defaults(types, k, dec)
    labels = read_labels(types, k, dec)
    old = {}
    if Path(a.out).exists():
        prev = json.loads(Path(a.out).read_text())
        old = {int(x["id"], 16): x["guid"] for x in prev.get("attributes", []) if not x.get("guidStandIn")}
    ids = {i for g in groups for i in g["ids"]}
    guids = {i: gu for i, gu in old.items() if i in ids}
    if a.scan_guids:
        for i, gu in scan_guids(k, ids - set(guids)).items():
            guids[i] = gu
    for i, gu in guids.items():  # a GUID that does not hash to its id is a bug in this file, never in the data
        if fnv1a(uuid.UUID(gu).bytes_le) != i:
            sys.exit(f"attributes: {gu} does not hash to 0x{i:08x}")
    doc = build(groups, defaults, labels, guids, game_info(k, a.game) | {"side": "server" if "server" in exe.name else "client"})
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out).write_text(json.dumps(doc, indent=1, ensure_ascii=False) + "\n")
    n = doc["attributes"]
    print(f"{a.out}: {len(n)} attributes in {len(groups)} groups, {sum(1 for x in n if not x['guidStandIn'])} GUIDs from the "
          f"data, {sum(1 for x in n if x['displayNameSource'] == 'screen')} screen labels, "
          f"{sum(1 for x in n if x['onPlayer'])} on the player template")
    return 0


# ------------------------------------------------------------------------------------------------------ emit ----
def cs_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def xml(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def cs_num(v, vtype):
    if v is None:
        return "null"
    if vtype == "float32":
        return repr(float(v)).replace("inf", "double.PositiveInfinity")
    return str(int(v))


def doc_of(x):
    parts = [f"{x['displayName']}: {x['group']} slot {x['slot']}, {x['type']}, {x['format']}"]
    if x["formula"]:
        parts.append(f"= {x['formula']}")
    if x["playerDefault"] is not None:
        parts.append(f"player default {x['playerDefault']:g}" if isinstance(x["playerDefault"], float) else f"player default {x['playerDefault']}")
    elif not x["onPlayer"]:
        parts.append("not on players")
    if x["screenField"]:
        parts.append(f"Attributes screen: NetworkPlayerAttributes.{x['screenField']}")
    elif x["screenRow"]:
        parts.append("Attributes screen row (not in NetworkPlayerAttributes)")
    parts.append(x["id"] + (" (stand-in GUID: no game data names it)" if x["guidStandIn"] else ""))
    return "; ".join(parts) + "."


def emit(doc):
    attrs = doc["attributes"]
    game = doc.get("game", {})
    build_text = f"{game.get('side', 'client')} {game.get('steamBuild', '?')} (data {game.get('data', '?')})"
    seen = set()
    for x in attrs:
        i = ident(x["name"])
        if i in seen or i in ("Ids", "Guids", "All", "Table", "Count"):
            raise ValueError(f"duplicate identifier {i}")
        seen.add(i)
        if not x["displayName"]:
            raise ValueError(f"{x['name']}: no display name")
    p = ["// SPDX-License-Identifier: MIT",
         f"// Generated by tools/typegen/attributes.py from the game's attribute registry ({build_text}). Do not edit:",
         "// regenerate (docs/kiln/services/attributes.md, \"A new game build\").",
         "// <auto-generated/>",
         "namespace Kiln;",
         "",
         f"/// <summary>The game's {len(attrs)} attributes in {doc['groups']} groups (keen::AttributeContainerResource of {xml(build_text)}),",
         "/// by debug name: <c>GameAttributes.CritChance_Adder_Melee</c> is an <see cref=\"AttributeId\"/>, <c>GameAttributes.Ids.X</c> its",
         "/// number and <c>GameAttributes.Guids.X</c> its GUID (a stand-in for the attributes no game data names; it works the same).",
         "/// Each one's summary: its name players see, its group and slot, value type, <see cref=\"AttributeFormat\"/>, the game's",
         "/// formula, the default on a player and the Attributes screen field. Since 0.2.0-dev.32.37.</summary>",
         "public static partial class GameAttributes",
         "{"]
    for x in attrs:
        p.append(f"    /// <summary>{xml(doc_of(x))}</summary>")
        p.append(f"    public static readonly AttributeId {ident(x['name'])} = new({x['id']}u);")
    p += ["", "    /// <summary>The attribute ids as numbers (constants: for <c>switch</c> cases and attribute arguments).</summary>",
          "    public static class Ids", "    {"]
    for x in attrs:
        p.append(f"        /// <summary>{xml(x['displayName'])}.</summary>")
        p.append(f"        public const uint {ident(x['name'])} = {x['id']}u;")
    p += ["    }", "", "    /// <summary>The attribute GUIDs as text, the form game data and blocks reference an attribute by. A stand-in for",
          "    /// an attribute no game data names (its summary says so): 16 bytes with the attribute's FNV-1a, which the game",
          "    /// reads the same.</summary>", "    public static class Guids", "    {"]
    for x in attrs:
        p.append(f"        /// <summary>{xml(x['displayName'])}{' (stand-in)' if x['guidStandIn'] else ''}.</summary>")
        p.append(f"        public const string {ident(x['name'])} = {cs_str(x['guid'])};")
    p += ["    }", "",
          f"    internal const string Build = {cs_str(build_text)};", "",
          "    internal static readonly AttributeInfo[] Table =", "    ["]
    for x in attrs:
        tag = x["labelTag"] or "0x00000000"
        src = {"screen": "DisplayNameSource.Game", "curated": "DisplayNameSource.Catalog"}.get(x["displayNameSource"], "DisplayNameSource.Derived")
        p.append(
            f"        new({x['id']}u, {cs_str(x['name'])}, {cs_str(x['displayName'])}, {src}, {tag}u, {cs_str(x['group'])}, {x['slot']}, "
            f"AttributeValueType.{ {'sint32': 'Int32', 'uint32': 'UInt32', 'float32': 'Float32'}.get(x['type'], 'Float32') }, "
            f"AttributeFormat.{x['format']}, new Guid({cs_str(x['guid'])}), {str(x['guidStandIn']).lower()}, "
            f"{cs_num(x['playerDefault'], x['type'])}, {str(x['onPlayer']).lower()}, "
            f"{cs_str(x['formula']) if x['formula'] else 'null'}, {cs_str(x['screenField']) if x['screenField'] else 'null'}),")
    p += ["    ];", "}", ""]
    return "\n".join(p)


def cmd_emit(a):
    doc = json.loads(Path(a.snapshot).read_text())
    Path(a.out).write_text(emit(doc))
    print(f"{a.out}: {len(doc['attributes'])} attributes")
    return 0


# ----------------------------------------------------------------------------------------------------- check ----
def diff(snapshot, groups):
    """What a game build changed against the snapshot: (new, gone, changed) lists of text."""
    old = {x["id"]: x for x in snapshot["attributes"]}
    now = {}
    for g in groups:
        for slot, (name, aid) in enumerate(zip(g["names"], g["ids"])):
            now[f"0x{aid:08x}"] = {"name": name, "group": g["root"], "slot": slot, "type": g["type"]}
    new = [f"{i} {x['name']} ({x['group']} slot {x['slot']}, {x['type']})" for i, x in now.items() if i not in old]
    gone = [f"{i} {x['name']}" for i, x in old.items() if i not in now]
    changed = []
    for i, x in now.items():
        o = old.get(i)
        if o is None:
            continue
        for key in ("name", "group", "slot", "type"):
            if o[key] != x[key]:
                changed.append(f"{i} {o['name']}: {key} {o[key]} -> {x[key]}")
    return new, gone, changed


def npa_fields(types):
    """The leaf fields of keen::ecs::NetworkPlayerAttributes, dotted ("armorAttributes.physicalArmor")."""
    from kfc.refl import K_STRUCT  # noqa: E402
    out = set()

    def walk(tn, prefix):
        t = types.resolve(types.get(tn))
        for f in types.all_fields(t):
            ft = types.resolve(types.get(f["type"]))
            if ft and ft["kind"] == K_STRUCT and types.all_fields(ft):
                walk(f["type"], prefix + f["name"] + ".")
            else:
                out.add(prefix + f["name"])
    walk("keen::ecs::NetworkPlayerAttributes", "")
    return out


# The fields Kiln.Players' AttributeSheet decodes beside the ones SCREEN names (managed/services/Kiln.Players/AttributeSheet.cs).
SHEET_FIELDS = {"revivieData.state", "revivieData.duration", "revivieData.left", "lifeSteal", "manaSteal", "staminaSteal"}


def cmd_check(a):
    snapshot = json.loads(Path(a.snapshot).read_text())
    types, k, dec, exe = open_game(a.game, a.exe)
    new, gone, changed = diff(snapshot, read_container(types, k, dec))
    fields = npa_fields(types)
    want = {v[1] for v in SCREEN.values() if v[1]} | SHEET_FIELDS
    missing = sorted(want - fields)
    print(f"{len(snapshot['attributes'])} attributes in {a.snapshot}; game data {k.version.split('|')[0]} ({exe.name})")
    print("new on this build:", "; ".join(new) or "none")
    print("gone on this build:", "; ".join(gone) or "none")
    print("changed on this build:", "; ".join(changed) or "none")
    print("NetworkPlayerAttributes fields Kiln decodes that this build lacks:", ", ".join(missing) or "none")
    if new or gone or changed or missing:
        print("=> run `extract` on this build, then `emit`, and review the diff (a gone or moved attribute can break mods)")
        return 1
    return 0


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if "--check" in argv:  # the form playerstates.py takes: attributes.py --check --game <dir>
        argv.remove("--check")
        argv.insert(0, "check")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("extract")
    p.add_argument("--game", required=True)
    p.add_argument("--exe")
    p.add_argument("--scan-guids", action="store_true")
    p.add_argument("out", nargs="?", default=str(ROOT / "tools/typegen/data/attributes.json"))
    p = sub.add_parser("emit")
    p.add_argument("snapshot", nargs="?", default=str(ROOT / "tools/typegen/data/attributes.json"))
    p.add_argument("out", nargs="?", default=str(ROOT / "managed/Kiln.Api/GameAttributes.g.cs"))
    p = sub.add_parser("check")
    p.add_argument("--game", required=True)
    p.add_argument("--exe")
    p.add_argument("snapshot", nargs="?", default=str(ROOT / "tools/typegen/data/attributes.json"))
    a = ap.parse_args(argv)
    return {"extract": cmd_extract, "emit": cmd_emit, "check": cmd_check}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
