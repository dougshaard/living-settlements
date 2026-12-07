// Living Settlements -- domain/EquipPolicy.cpp
// See EquipPolicy.h. ASCII only.
#include "domain/EquipPolicy.h"

namespace ls {
namespace domain {

int clampGuardClass(int v) {
    return (v >= 0 && v < CLASS_COUNT) ? v : CLASS_RECRUIT;
}

const char* guardClassLogName(int c) {
    switch (c) {
        case CLASS_TANK:    return "Tanque";
        case CLASS_SHOOTER: return "Atirador";
        case CLASS_ASSAULT: return "Assalto";
        case CLASS_MEDIC:   return "Socorrista";
        default:            return "Recruta";
    }
}

const char* loadSlotLogName(int s) {
    switch (s) {
        case SLOT_WEAPON:  return "arma";
        case SLOT_SIDEARM: return "arma reserva";
        case SLOT_AMMO:    return "municao";
        case SLOT_HEAD:    return "cabeca";
        case SLOT_BODY:    return "corpo";
        case SLOT_SHIRT:   return "camisa";
        case SLOT_LEGS:    return "pernas";
        case SLOT_BOOTS:   return "botas";
        default:           return "?";
    }
}

const char* equipSubLogName(int sub) {
    switch (sub) {
        case SUB_KATANA:       return "katanas";
        case SUB_SABRE:        return "sabres";
        case SUB_BLUNT:        return "contundentes";
        case SUB_HEAVY:        return "armas pesadas";
        case SUB_HACKER:       return "cutelos";
        case SUB_POLEARM:      return "hastes";
        case SUB_CROSSBOW:     return "bestas";
        case SUB_AMMO:         return "virotes";
        case SUB_CLOTH:        return "roupa";
        case SUB_LIGHT:        return "armadura leve";
        case SUB_MEDIUM:       return "armadura media";
        case SUB_HEAVY_ARMOUR: return "armadura pesada";
        default:               return "?";
    }
}

EquipKind kindOfWeapon(int skillCategory) {
    EquipKind k;
    int sub = SUB_NONE;
    switch (skillCategory) {
        case 0: sub = SUB_KATANA; break;
        case 1: sub = SUB_SABRE; break;
        case 2: sub = SUB_BLUNT; break;
        case 3: sub = SUB_HEAVY; break;
        case 4: sub = SUB_HACKER; break;
        case 8: sub = SUB_POLEARM; break;
        default: break;
    }
    if (sub != SUB_NONE) {
        k.category = EQ_MELEE;
        k.sub = sub;
    }
    return k;
}

EquipKind kindOfCrossbow() {
    EquipKind k;
    k.category = EQ_RANGED;
    k.sub = SUB_CROSSBOW;
    return k;
}

EquipKind kindOfAmmo() {
    EquipKind k;
    k.category = EQ_RANGED;
    k.sub = SUB_AMMO;
    return k;
}

EquipKind kindOfArmour(int attachSlot, int armourClass) {
    EquipKind k;
    int body = BODY_NONE;
    switch (attachSlot) {
        case 3: body = BODY_HEAD; break;
        case 5: body = BODY_TORSO; break;
        case 6: body = BODY_LEGS; break;
        case 8: body = BODY_SHIRT; break;
        case 9: body = BODY_BOOTS; break;
        default: break;
    }
    if (body == BODY_NONE) {
        return k;
    }
    k.category = EQ_ARMOUR;
    k.body = body;
    switch (armourClass) {
        case 1:  k.sub = SUB_LIGHT; break;
        case 2:  k.sub = SUB_MEDIUM; break;
        case 3:  k.sub = SUB_HEAVY_ARMOUR; break;
        default: k.sub = SUB_CLOTH; break;
    }
    return k;
}

namespace {

int bodyOfSlot(int loadSlot) {
    switch (loadSlot) {
        case SLOT_HEAD:  return BODY_HEAD;
        case SLOT_BODY:  return BODY_TORSO;
        case SLOT_SHIRT: return BODY_SHIRT;
        case SLOT_LEGS:  return BODY_LEGS;
        case SLOT_BOOTS: return BODY_BOOTS;
        default:         return BODY_NONE;
    }
}

const int MELEE_SUBS[] = { SUB_KATANA, SUB_SABRE, SUB_BLUNT, SUB_HEAVY,
                           SUB_HACKER, SUB_POLEARM, SUB_NONE };
const int WEAPON_SUBS[] = { SUB_KATANA, SUB_SABRE, SUB_BLUNT, SUB_HEAVY,
                            SUB_HACKER, SUB_POLEARM, SUB_CROSSBOW, SUB_NONE };
const int AMMO_SUBS[] = { SUB_AMMO, SUB_NONE };
const int ARMOUR_SUBS[] = { SUB_HEAVY_ARMOUR, SUB_MEDIUM, SUB_LIGHT, SUB_CLOTH,
                            SUB_NONE };
const int NO_SUBS[] = { SUB_NONE };

const int* subsOf(int loadSlot) {
    switch (loadSlot) {
        case SLOT_WEAPON:  return WEAPON_SUBS;
        case SLOT_SIDEARM: return MELEE_SUBS;
        case SLOT_AMMO:    return AMMO_SUBS;
        case SLOT_HEAD:
        case SLOT_BODY:
        case SLOT_SHIRT:
        case SLOT_LEGS:
        case SLOT_BOOTS:   return ARMOUR_SUBS;
        default:           return NO_SUBS;
    }
}

} // namespace

bool fitsSlot(const EquipKind& k, int loadSlot) {
    if (!k.known()) {
        return false;
    }
    switch (loadSlot) {
        case SLOT_WEAPON:
            return k.category == EQ_MELEE
                || (k.category == EQ_RANGED && k.sub == SUB_CROSSBOW);
        case SLOT_SIDEARM:
            return k.category == EQ_MELEE;
        case SLOT_AMMO:
            return k.category == EQ_RANGED && k.sub == SUB_AMMO;
        default:
            return k.category == EQ_ARMOUR && k.body != BODY_NONE
                && k.body == bodyOfSlot(loadSlot);
    }
}

int subOfSlot(int loadSlot, int index) {
    const int* subs = subsOf(loadSlot);
    for (int i = 0; subs[i] != SUB_NONE; ++i) {
        if (i == index) {
            return subs[i];
        }
    }
    return SUB_NONE;
}

int subCountOfSlot(int loadSlot) {
    const int* subs = subsOf(loadSlot);
    int n = 0;
    while (subs[n] != SUB_NONE) {
        ++n;
    }
    return n;
}

// Read from the game files on 2026-12-07 (gamedata.base, Newwworld.mod,
// rebirth.mod): every name below is a record of the base game.
const char* suggestedName(int guardClass, int loadSlot) {
    switch (guardClass) {
        case CLASS_TANK:
            switch (loadSlot) {
                case SLOT_WEAPON: return "Desert Sabre";
                case SLOT_HEAD:   return "Samurai Helmet";
                case SLOT_BODY:   return "Samurai Armour";
                case SLOT_SHIRT:  return "Chainmail";
                case SLOT_LEGS:   return "Samurai Legplates";
                case SLOT_BOOTS:  return "Samurai Boots";
                default:          return "";
            }
        case CLASS_SHOOTER:
            switch (loadSlot) {
                case SLOT_WEAPON:  return "Ranger";
                case SLOT_SIDEARM: return "Wakizashi";
                case SLOT_AMMO:    return "Bolts [Regulars]";
                case SLOT_BODY:    return "Dustcoat";
                case SLOT_SHIRT:   return "Leather Turtleneck";
                case SLOT_LEGS:    return "Samurai Clothpants";
                case SLOT_BOOTS:   return "Drifter's Boots";
                default:           return "";
            }
        case CLASS_ASSAULT:
            switch (loadSlot) {
                case SLOT_WEAPON: return "Katana";
                case SLOT_HEAD:   return "Flared Helmet";
                case SLOT_BODY:   return "Plate Jacket";
                case SLOT_SHIRT:  return "Leather Turtleneck";
                case SLOT_LEGS:   return "Samurai Clothpants";
                case SLOT_BOOTS:  return "Plated Longboots";
                default:          return "";
            }
        case CLASS_MEDIC:
            switch (loadSlot) {
                case SLOT_WEAPON: return "Wakizashi";
                case SLOT_BODY:   return "Dustcoat";
                case SLOT_SHIRT:  return "Leather Turtleneck";
                case SLOT_LEGS:   return "Samurai Clothpants";
                case SLOT_BOOTS:  return "Drifter's Boots";
                default:          return "";
            }
        default:
            return "";
    }
}

int suggestedSub(int guardClass, int loadSlot) {
    const bool armour = loadSlot == SLOT_HEAD || loadSlot == SLOT_BODY
        || loadSlot == SLOT_SHIRT || loadSlot == SLOT_LEGS
        || loadSlot == SLOT_BOOTS;
    switch (guardClass) {
        case CLASS_TANK:
            if (loadSlot == SLOT_WEAPON) { return SUB_SABRE; }
            if (loadSlot == SLOT_SHIRT)  { return SUB_MEDIUM; }
            return armour ? SUB_HEAVY_ARMOUR : SUB_NONE;
        case CLASS_SHOOTER:
            if (loadSlot == SLOT_WEAPON)  { return SUB_CROSSBOW; }
            if (loadSlot == SLOT_SIDEARM) { return SUB_KATANA; }
            if (loadSlot == SLOT_AMMO)    { return SUB_AMMO; }
            if (loadSlot == SLOT_HEAD)    { return SUB_NONE; }
            return armour ? SUB_LIGHT : SUB_NONE;
        case CLASS_ASSAULT:
            if (loadSlot == SLOT_WEAPON) { return SUB_KATANA; }
            if (loadSlot == SLOT_SHIRT || loadSlot == SLOT_LEGS) {
                return SUB_LIGHT;
            }
            return armour ? SUB_MEDIUM : SUB_NONE;
        case CLASS_MEDIC:
            if (loadSlot == SLOT_WEAPON) { return SUB_KATANA; }
            if (loadSlot == SLOT_HEAD)   { return SUB_NONE; }
            return armour ? SUB_LIGHT : SUB_NONE;
        default:
            return SUB_NONE;
    }
}

int craftNeed(int guardsWithout, int inStock, int beingMade) {
    if (guardsWithout < 0) { guardsWithout = 0; }
    if (inStock < 0)       { inStock = 0; }
    if (beingMade < 0)     { beingMade = 0; }
    const int need = guardsWithout - inStock - beingMade;
    return need > 0 ? need : 0;
}

int ammoToFetch(int has) {
    if (has < 0) {
        has = 0;
    }
    return has < AMMO_LOW_UNITS ? AMMO_FULL_UNITS - has : 0;
}

int attachSlotOfPlace(int loadSlot) {
    switch (loadSlot) {
        case SLOT_HEAD:  return 3;
        case SLOT_BODY:  return 5;
        case SLOT_LEGS:  return 6;
        case SLOT_SHIRT: return 8;
        case SLOT_BOOTS: return 9;
        default:         return -1;
    }
}

int trainPreference(int guardClass, int trainKind) {
    switch (guardClass) {
        case CLASS_SHOOTER:
            // The training turret first; the dummy when there is none free.
            if (trainKind == TRAINS_TURRET) { return 3; }
            return trainKind == TRAINS_MELEE ? 1 : 0;
        case CLASS_ASSAULT:
            if (trainKind == TRAINS_MELEE)    { return 3; }
            return trainKind == TRAINS_ASSASSIN ? 2 : 0;
        case CLASS_TANK:
        case CLASS_MEDIC:
            return trainKind == TRAINS_MELEE ? 3 : 0;
        default:
            // The recruit learns a bit of everything.
            return 1;
    }
}

} // namespace domain
} // namespace ls
