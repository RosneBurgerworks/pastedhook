#pragma once

namespace hacks::shared::silent_nonbullet
{
// Subset of ETFWeaponType from game/shared/tf/tf_shareddefs.h. The full SDK header requires generated protobuf headers.
constexpr int TF_WEAPON_BAT                      = 1;
constexpr int TF_WEAPON_BAT_WOOD                 = 2;
constexpr int TF_WEAPON_BOTTLE                   = 3;
constexpr int TF_WEAPON_FIREAXE                  = 4;
constexpr int TF_WEAPON_CLUB                     = 5;
constexpr int TF_WEAPON_CROWBAR                  = 6;
constexpr int TF_WEAPON_KNIFE                    = 7;
constexpr int TF_WEAPON_FISTS                    = 8;
constexpr int TF_WEAPON_SHOVEL                   = 9;
constexpr int TF_WEAPON_WRENCH                   = 10;
constexpr int TF_WEAPON_BONESAW                  = 11;
constexpr int TF_WEAPON_SYRINGEGUN_MEDIC         = 20;
constexpr int TF_WEAPON_ROCKETLAUNCHER           = 22;
constexpr int TF_WEAPON_GRENADELAUNCHER          = 23;
constexpr int TF_WEAPON_PIPEBOMBLAUNCHER         = 24;
constexpr int TF_WEAPON_FLAMETHROWER             = 25;
constexpr int TF_WEAPON_PDA                      = 45;
constexpr int TF_WEAPON_PDA_ENGINEER_BUILD       = 46;
constexpr int TF_WEAPON_PDA_ENGINEER_DESTROY     = 47;
constexpr int TF_WEAPON_PDA_SPY                  = 48;
constexpr int TF_WEAPON_BUILDER                  = 49;
constexpr int TF_WEAPON_FLAMETHROWER_ROCKET      = 52;
constexpr int TF_WEAPON_FLAREGUN                 = 58;
constexpr int TF_WEAPON_JAR                      = 60;
constexpr int TF_WEAPON_COMPOUND_BOW             = 61;
constexpr int TF_WEAPON_SWORD                    = 64;
constexpr int TF_WEAPON_ROCKETLAUNCHER_DIRECTHIT = 65;
constexpr int TF_WEAPON_JAR_MILK                 = 70;
constexpr int TF_WEAPON_CROSSBOW                 = 73;
constexpr int TF_WEAPON_STICKBOMB                = 74;
constexpr int TF_WEAPON_PARTICLE_CANNON          = 79;
constexpr int TF_WEAPON_MECHANICAL_ARM           = 80;
constexpr int TF_WEAPON_DRG_POMSON               = 81;
constexpr int TF_WEAPON_FLAREGUN_REVENGE         = 84;
constexpr int TF_WEAPON_CLEAVER                  = 86;
constexpr int TF_WEAPON_CANNON                   = 91;
constexpr int TF_WEAPON_SLAP                     = 106;
constexpr int TF_WEAPON_JAR_GAS                  = 107;
constexpr int TF_WEAPON_FLAME_BALL               = 109;
} // namespace hacks::shared::silent_nonbullet
