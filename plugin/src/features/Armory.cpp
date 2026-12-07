// Living Settlements -- features/Armory.cpp
// ARSENAL: see Armory.h. ASCII only. Symbols used, all checked in
// KenshiLib/Include/kenshi:
//   GameDataContainer::getDataOfType(lektor<GameData*>&, itemType)
//                                         (as features/DevKit reads it)
//   GameData::stringID, name, idata       GameData.h:166
//   GameData::getReferenceListIfExists    GameData.h:131
//   itemType WEAPON, ARMOUR, CROSSBOW, ITEM; ITEM_AMMO      Enums.h:242
//   Building::getBuildingClass()          Building.h:233
//   BCTYPE_STORAGE, BCTYPE_CRAFTING       Building.h:19, :22
//   Building::getProductionBuilding()     Building.h:287
//   Building::getInventory() const        Building.h:344
//   CraftingBuilding::getAvailableCrafts  CraftingBuilding.h:104
//   CraftingBuilding::_addCraft           CraftingBuilding.h:105
//   CraftingBuilding::crafting            CraftingBuilding.h:112
//   CraftingItem::item                    CraftingBuilding.h:28
//   GameDataGroup::g1, g2                 GameDataGroup.h:10
//   YesNoMaybe(ynm)                       util/YesNoMaybe.h
//   Inventory::getAllItems() const        Inventory.h:227
//   Inventory::removeItemDontDestroy_returnsItem            Inventory.h:172
//   Inventory::addItem(Item*, int, bool, bool)              Inventory.h:149
//   Inventory::hasItem(Item*) const       Inventory.h:180
//   Inventory::equipItem(Item*)           Inventory.h:205
//   Inventory::getSectionOfType(AttachSlot)                 Inventory.h:141
//   Inventory::getPrimaryWeapon(), getSecondaryWeapon()     Inventory.h:189
//   InventorySection::addItem(Item*, int) Inventory.h:40
//   InventoryItemBase::slotType, isEquipped, quantity       Item.h:71, :78, :80
//   RootObjectBase::data                  (as features/Logistics reads it)
//   Character::getInventory()             Character.h:380
//   and the reads features/Barracks.cpp already does on a guard.
// The only order is adapters::emitPreposition (Character::setDestination).
// The pieces are moved in one tick, with the write fence open and the
// thread queues clear, as features/Logistics does. GOLDEN RULE (the same
// one): a piece taken out of an inventory never stays loose -- it goes on
// the guard, or into his backpack, or back where it came from; the ground
// is the last resort, destroying never.
#include "features/Armory.h"
#include "features/Barracks.h"
#include "features/Garrison.h"
#include "features/Patrols.h"
#include "features/Houses.h"
#include "core/RunSwitches.h"
#include "core/Diagnostics.h"
#include "core/Territory.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"
#include "core/SaveState.h"
#include "adapters/OrderEmitter.h"
#include "adapters/BuildingKey.h"
#include "domain/HousePolicy.h"
#include "domain/HaulPolicy.h"
#include "domain/PatrolRoute.h"
#include "domain/BarracksPolicy.h"
#include "domain/EquipPolicy.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/CharBody.h>
#include <kenshi/Tasker.h>
#include <kenshi/Town.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Building/CraftingBuilding.h>
#include <kenshi/GameDataGroup.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/Gear.h>
#include <kenshi/GameData.h>
#include <kenshi/Enums.h>
#include <kenshi/util/YesNoMaybe.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace ls {
namespace features {

namespace {

// Hard caps.
static const uint32_t ARM_MAX_CHARS     = 512;
static const int      ARM_MAX_GUARDS    = 64;
static const int      ARM_MAX_BUILDINGS = 512;
static const size_t   ARM_MAX_SOURCES   = 128;
static const uint32_t ARM_MAX_ITEMS     = 512;    // read in one inventory
static const uint32_t ARM_MAX_DATA      = 8192;   // records of one type
static const size_t   ARM_MAX_QUEUE     = 64;     // a bench queue longer
                                                  // than this is not read
static const int      ARM_MAX_DRESS     = 6;      // pieces put on per round
static const size_t   ARM_MAX_TRIPS     = 3;      // guards walking at once
static const int      ARM_MAX_ORDERS    = 6;      // move orders per round
static const int      ARM_MAX_STACKS    = 8;      // stacks of bolts per move
static const size_t   ARM_MAX_BLOCKED   = 512;
// A guard walking to a container is told again after this many rounds.
static const unsigned long ARM_RESEND_ROUNDS = 3;
// And gives up after this many (~5 min).
static const unsigned long ARM_TRIP_ROUNDS   = 30;
// A piece that did not go on a guard is not tried on him again for this
// long (~30 min) once the way of putting on is proven...
static const unsigned long ARM_BLOCK_ROUNDS  = 180;
// ...and for this long (~30 s) while it is not.
static const unsigned long ARM_RETRY_ROUNDS  = 3;
// What a bench offers is read again after this many rounds (~5 min).
static const unsigned long ARM_CRAFTS_REFRESH = 30;
// No craft order on a bench with this many in its queue.
static const size_t   ARM_BENCH_QUEUE   = 4;
// Craft orders that did not make the queue grow before orders are off.
static const int      ARM_CRAFT_FAILS   = 3;
// An order of the mod that the bench queue does not show is counted as
// "being made" until the piece appears in the base, or for this long
// (~30 min).
static const unsigned long ARM_OWN_ORDER_ROUNDS = 180;

// ---- the catalogue (once per world) ----
std::vector<CatalogueEntry> g_catalogue;      // sorted by name
std::vector<GameData*>      g_catalogueData;  // same order
std::map<GameData*, int>    g_indexOf;
std::map<std::string, int>  g_indexOfSid;
std::map<std::string, std::string> g_ammoOf;  // crossbow sid -> bolts sid
bool g_catalogueBuilt = false;

// ---- what the module remembers (not saved) ----
struct Trip {
    std::string   container;   // adapters::buildingKey
    std::string   containerName;
    unsigned long since;
    unsigned long lastOrder;
    Trip() : since(0), lastOrder(0) {}
};

struct BenchCrafts {
    unsigned long round;
    std::vector<std::pair<GameData*, GameData*> > crafts;
    BenchCrafts() : round(0) {}
};

unsigned long g_round = 0;
std::map<std::string, Trip> g_trips;                // guard -> trip
std::map<std::string, unsigned long> g_blocked;     // "guard|sid" -> until
std::map<std::string, unsigned long> g_craftRefused; // "bench|sid" -> until
bool g_noEmptyLogged = false;
std::map<std::string, BenchCrafts> g_benchCrafts;   // bench -> what it offers
domain::OrderProof g_dress;
bool g_wayTried[domain::TRAIN_ORDER_VARIANTS] = { false, false, false };
bool g_craftsRead = false;
bool g_craftTried = false;
bool g_craftProven = false;
bool g_craftDead = false;
int  g_craftFails = 0;
int  g_craftOrders = 0;
// The mod's own orders, by piece: how many, the stock of the piece when the
// last one was given, and when.
struct OwnOrders {
    int           count;
    int           stockAt;
    unsigned long round;
    OwnOrders() : count(0), stockAt(0), round(0) {}
};
std::map<GameData*, OwnOrders> g_ownOrders;
bool g_queueBlindLogged = false;
std::string g_summary;
ArmoryView g_view;

// ---- one round ----
struct Source {
    Building*          b;
    Inventory*         inv;
    CraftingBuilding*  cb;        // a bench; 0 for a storage
    std::string        key;
    std::string        name;
    std::string        quartel;   // the Quartel it is inside ("" for a bench)
    domain::RoutePoint at;
    size_t             queue;     // crafts queued (a bench)
    std::map<GameData*, int> units;   // catalogue pieces lying in it
    std::set<Item*>    skip;      // pieces being made: not to be taken
    Source() : b(0), inv(0), cb(0), queue(0) {}
};

struct Want {
    int       place;       // domain::LoadSlot
    GameData* gd;
    int       index;       // in the catalogue
    bool      satisfied;
    int       has;         // bolts he has (the ammunition place)
    Want() : place(0), gd(0), index(-1), satisfied(false), has(0) {}
};

struct Guard {
    Character*         c;
    Inventory*         inv;
    std::string        key;
    std::string        name;
    std::string        home;
    int                cls;
    bool               locked;
    bool               present;   // can be ordered now
    bool               forMod;    // idle, or busy by the mod's own doing
    bool               idle;
    domain::RoutePoint here;
    std::vector<Want>  wants;
    std::map<GameData*, int> loose;   // catalogue pieces in his backpack
    Guard() : c(0), inv(0), cls(0), locked(false), present(false),
              forMod(false), idle(false) {}
};

domain::RoutePoint pointOf(const Ogre::Vector3& v) {
    return domain::RoutePoint(v.x, v.y, v.z);
}

Ogre::Vector3 vectorOf(const domain::RoutePoint& p) {
    return Ogre::Vector3(static_cast<float>(p.x), static_cast<float>(p.y),
                         static_cast<float>(p.z));
}

bool alive(Character* c) {
    return c != 0 && c->isAnimal() == 0 && !c->isDead();
}

bool ableNow(Character* c) {
    return alive(c) && !c->isUnconcious()
        && c->canTakePlayerOrdersAtThisTime();
}

template <typename T>
void freeList(lektor<T>& list) {
    if (list.stuff != 0) {
        free(list.stuff);
        list.stuff = 0;
        list.count = 0;
        list.maxSize = 0;
    }
}

int intOf(GameData* d, const char* key, int def) {
    const auto it = d->idata.find(key);
    return it != d->idata.end() ? it->second : def;
}

const std::string& nameOf(GameData* gd) {
    static const std::string none("?");
    return gd != 0 ? gd->name : none;
}

int indexOf(GameData* gd) {
    std::map<GameData*, int>::const_iterator it = g_indexOf.find(gd);
    return it != g_indexOf.end() ? it->second : -1;
}

bool isAmmo(int index) {
    return index >= 0
        && g_catalogue[static_cast<size_t>(index)].sub == domain::SUB_AMMO;
}

// A piece any race can wear: until one way of putting a piece on is proven
// only such a piece is tried, so that a "no" is the way's and not the
// race's.
bool anyRaceWears(GameData* gd) {
    const Ogre::vector<GameDataReference>::type* refs =
        gd->getReferenceListIfExists("races exclude");
    return refs == 0 || refs->empty();
}

// ---- the catalogue ----
struct ByName {
    bool operator()(const std::pair<CatalogueEntry, GameData*>& a,
                    const std::pair<CatalogueEntry, GameData*>& b) const {
        if (a.first.name != b.first.name) {
            return a.first.name < b.first.name;
        }
        return a.first.sid < b.first.sid;
    }
};

// mode: 0 melee weapon, 1 armour, 2 crossbow, 3 item (bolts only)
void addRecords(GameWorld* world, itemType type, int mode,
                std::set<std::string>& seen,
                std::vector<std::pair<CatalogueEntry, GameData*> >& out) {
    lektor<GameData*> list;
    world->gamedata.getDataOfType(list, type);
    uint32_t n = list.size();
    if (n > ARM_MAX_DATA) {
        n = ARM_MAX_DATA;
    }
    for (uint32_t i = 0; i < n; ++i) {
        GameData* d = list[i];
        if (d == 0 || d->stringID.empty() || d->name.empty()) {
            continue;
        }
        domain::EquipKind k;
        if (mode == 0) {
            k = domain::kindOfWeapon(intOf(d, "skill category", -1));
        } else if (mode == 1) {
            k = domain::kindOfArmour(intOf(d, "slot", -1),
                                     intOf(d, "class", 0));
        } else if (mode == 2) {
            k = domain::kindOfCrossbow();
        } else if (intOf(d, "item function", 0)
                       == static_cast<int>(ITEM_AMMO)) {
            k = domain::kindOfAmmo();
        }
        if (!k.known() || !seen.insert(d->stringID).second) {
            continue;
        }
        CatalogueEntry e;
        e.sid = d->stringID;
        e.name = d->name;
        e.category = k.category;
        e.sub = k.sub;
        e.body = k.body;
        out.push_back(std::make_pair(e, d));
    }
    freeList(list);
}

void buildCatalogue(GameWorld* world) {
    g_catalogue.clear();
    g_catalogueData.clear();
    g_indexOf.clear();
    g_indexOfSid.clear();
    std::set<std::string> seen;
    std::vector<std::pair<CatalogueEntry, GameData*> > all;
    addRecords(world, WEAPON, 0, seen, all);
    addRecords(world, ARMOUR, 1, seen, all);
    addRecords(world, CROSSBOW, 2, seen, all);
    addRecords(world, ITEM, 3, seen, all);
    std::sort(all.begin(), all.end(), ByName());
    int melee = 0, bows = 0, bolts = 0, armour = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        const CatalogueEntry& e = all[i].first;
        g_indexOf[all[i].second] = static_cast<int>(i);
        g_indexOfSid[e.sid] = static_cast<int>(i);
        g_catalogue.push_back(e);
        g_catalogueData.push_back(all[i].second);
        if (e.category == domain::EQ_MELEE) {
            ++melee;
        } else if (e.category == domain::EQ_ARMOUR) {
            ++armour;
        } else if (e.sub == domain::SUB_AMMO) {
            ++bolts;
        } else {
            ++bows;
        }
    }
    // The bolts each crossbow shoots: GameDataReference::sid of the first
    // entry of its list "ammo" that is a piece of the catalogue
    // (GameData.h:198).
    g_ammoOf.clear();
    for (size_t i = 0; i < g_catalogue.size(); ++i) {
        if (g_catalogue[i].sub != domain::SUB_CROSSBOW) {
            continue;
        }
        const Ogre::vector<GameDataReference>::type* refs =
            g_catalogueData[i]->getReferenceListIfExists("ammo");
        for (size_t r = 0; refs != 0 && r < refs->size() && r < 8; ++r) {
            std::map<std::string, int>::const_iterator at =
                g_indexOfSid.find((*refs)[r].sid);
            if (at != g_indexOfSid.end() && isAmmo(at->second)) {
                g_ammoOf[g_catalogue[i].sid] = (*refs)[r].sid;
                break;
            }
        }
    }
    g_catalogueBuilt = true;
    std::ostringstream s;
    s << "ARSENAL: catalogo de equipamento lido -- " << g_catalogue.size()
      << " peca(s): " << melee << " arma(s) corpo a corpo, " << bows
      << " besta(s), " << bolts << " tipo(s) de virote, " << armour
      << " peca(s) de armadura";
    diag::milestone(s.str());
}

// ---- inventories ----
int unitsOf(Item* it, int index) {
    const int q = it->quantity;
    if (isAmmo(index)) {
        return q > 0 ? q : 0;
    }
    return q > 0 ? q : 1;   // a weapon or an armour piece is one piece
}

// The catalogue pieces of an inventory: the loose ones (not worn) and,
// when asked, the worn ones.
void readInventory(Inventory* inv, const std::set<Item*>* skip,
                   std::map<GameData*, int>& loose,
                   std::map<GameData*, int>* worn) {
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > ARM_MAX_ITEMS) {
        n = ARM_MAX_ITEMS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it == 0 || it->data == 0) {
            continue;
        }
        const int index = indexOf(it->data);
        if (index < 0 || (skip != 0 && skip->count(it) != 0)) {
            continue;
        }
        if (it->isEquipped) {
            if (worn != 0) {
                (*worn)[it->data] += unitsOf(it, index);
            }
        } else {
            loose[it->data] += unitsOf(it, index);
        }
    }
}

// A loose piece of this record in an inventory.
Item* findLoose(Inventory* inv, GameData* gd, const std::set<Item*>* skip) {
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > ARM_MAX_ITEMS) {
        n = ARM_MAX_ITEMS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && it->data == gd && !it->isEquipped
            && (skip == 0 || skip->count(it) == 0)) {
            return it;
        }
    }
    return 0;
}

int countUnits(Inventory* inv, GameData* gd) {
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > ARM_MAX_ITEMS) {
        n = ARM_MAX_ITEMS;
    }
    int total = 0;
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && it->data == gd && it->quantity > 0) {
            total += it->quantity;
        }
    }
    return total;
}

// A free piece goes into `first`, else into `second`; the ground beside
// `second`'s owner is the last resort (kept, never destroyed).
void giveBack(Item* piece, Inventory* first, Inventory* second,
              const char* what) {
    if (piece == 0) {
        return;
    }
    if (first != 0 && first->addItem(piece, 1, false, false)) {
        return;
    }
    if (second != 0 && second != first
        && second->addItem(piece, 1, false, false)) {
        return;
    }
    Inventory* last = second != 0 ? second : first;
    if (last != 0) {
        last->addItem(piece, 1, true, false);
    }
    diag::error(std::string("ARSENAL: \"") + nameOf(piece->data) + "\" ("
                + what + ") nao coube em lugar nenhum -- ficou no chao "
                "(conservada)");
}

// Bolts: as features/Logistics moves a stack -- the units that really left
// the source are measured, Item::quantity of the piece returned is not
// trusted.
int moveUnits(Inventory* src, Inventory* dst, GameData* gd, int want,
              const std::set<Item*>* skip) {
    int moved = 0;
    for (int guard = 0; guard < ARM_MAX_STACKS && moved < want; ++guard) {
        Item* it = findLoose(src, gd, skip);
        if (it == 0 || it->quantity <= 0) {
            break;
        }
        int take = it->quantity;
        if (take > want - moved) {
            take = want - moved;
        }
        const int before = countUnits(src, gd);
        Item* removed = src->removeItemDontDestroy_returnsItem(it, take, true);
        if (removed == 0) {
            break;
        }
        const int delta = before - countUnits(src, gd);
        const int got = delta > 0 ? delta : take;
        if (!dst->addItem(removed, got, false, false)) {
            if (!src->addItem(removed, got, false, false)) {
                src->addItem(removed, got, true, false);
                diag::error("ARSENAL: virotes nao voltaram ao recipiente -- "
                            "ficaram no chao (conservados)");
            }
            break;
        }
        moved += got;
    }
    return moved;
}

// ---- blocks ----
std::string pairKey(const std::string& guard, const std::string& sid) {
    return guard + "|" + sid;
}

void block(const std::string& guard, const std::string& sid,
           unsigned long rounds) {
    if (g_blocked.size() > ARM_MAX_BLOCKED) {
        for (std::map<std::string, unsigned long>::iterator it =
                 g_blocked.begin();
             it != g_blocked.end();) {
            if (it->second <= g_round) {
                g_blocked.erase(it++);
            } else {
                ++it;
            }
        }
        if (g_blocked.size() > ARM_MAX_BLOCKED) {
            g_blocked.clear();
        }
    }
    g_blocked[pairKey(guard, sid)] = g_round + rounds;
}

bool blocked(const std::string& guard, const std::string& sid) {
    std::map<std::string, unsigned long>::const_iterator it =
        g_blocked.find(pairKey(guard, sid));
    return it != g_blocked.end() && g_round < it->second;
}

// Rounds a block still has to run; 0 = not blocked.
unsigned long blockLeft(const std::string& guard, const std::string& sid) {
    std::map<std::string, unsigned long>::const_iterator it =
        g_blocked.find(pairKey(guard, sid));
    return it != g_blocked.end() && g_round < it->second
               ? it->second - g_round : 0;
}

// ---- putting a piece on ----
const char* wayText(int way) {
    switch (way) {
        case 0:  return "Inventory::equipItem";
        case 1:  return "Inventory::addItem (o jogo escolhe o lugar)";
        default: return "InventorySection::addItem no lugar da peca";
    }
}

// The three ways of putting a FREE piece on a person (not proven in the
// game). Nothing is returned: the result is read on the piece afterwards.
void applyWay(int way, Inventory* ginv, Item* piece) {
    if (!g_wayTried[way]) {
        // Breadcrumb: if the game dies inside the call, the log says where.
        g_wayTried[way] = true;
        std::ostringstream s;
        s << "ARSENAL: primeira chamada do jeito " << (way + 1)
          << " de vestir (" << wayText(way) << ") -- se o jogo fechar "
          << "agora, foi aqui";
        diag::milestone(s.str());
        diag::flush();
    }
    if (way == 0) {
        ginv->equipItem(piece);
    } else if (way == 1) {
        ginv->addItem(piece, 1, false, false);
    } else {
        InventorySection* sec = ginv->getSectionOfType(piece->slotType);
        if (sec != 0) {
            sec->addItem(piece, 1);
        }
    }
}

// The piece the guard wears in the place of this want and that is not the
// listed one; 0 = the place is empty (or holds a listed piece).
Item* occupantOf(const Guard& g, const Want& w) {
    if (w.place == domain::SLOT_AMMO) {
        return 0;
    }
    if (w.place == domain::SLOT_WEAPON || w.place == domain::SLOT_SIDEARM) {
        Weapon* held = w.place == domain::SLOT_WEAPON
                           ? g.inv->getPrimaryWeapon()
                           : g.inv->getSecondaryWeapon();
        if (held == 0) {
            return 0;
        }
        Item* it = held;
        for (size_t i = 0; i < g.wants.size(); ++i) {
            if (g.wants[i].gd == it->data) {
                return 0;   // a listed weapon of his: it stays
            }
        }
        return it->isEquipped ? it : 0;
    }
    const int attach = domain::attachSlotOfPlace(w.place);
    const lektor<Item*>& all = g.inv->getAllItems();
    uint32_t n = all.size();
    if (n > ARM_MAX_ITEMS) {
        n = ARM_MAX_ITEMS;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && it->isEquipped && it->data != w.gd
            && static_cast<int>(it->slotType) == attach) {
            return it;
        }
    }
    return 0;
}

void dressFailed(const Guard& g, const Want& w) {
    const std::string& sid = g_catalogue[static_cast<size_t>(w.index)].sid;
    if (g_dress.proven) {
        // The way is right: it is this piece on this guard (his race does
        // not wear it, say).
        block(g.key, sid, ARM_BLOCK_ROUNDS);
        std::ostringstream s;
        s << "VESTIR: \"" << nameOf(w.gd) << "\" NAO ficou em \"" << g.name
          << "\" (" << domain::loadSlotLogName(w.place) << ") -- nao e "
          << "tentada nele de novo por uns " << (ARM_BLOCK_ROUNDS / 6)
          << " min (a raca dele pode nao usar essa peca)";
        diag::milestone(s.str());
        return;
    }
    block(g.key, sid, ARM_RETRY_ROUNDS);
    const int was = g_dress.variant;
    if (!domain::noteOrderResult(g_dress, false)) {
        return;
    }
    std::ostringstream s;
    if (g_dress.dead) {
        s << "VESTIR: nenhum dos " << domain::TRAIN_ORDER_VARIANTS
          << " jeitos de vestir colocou uma peca num guarda -- o Arsenal "
          << "fica DESLIGADO neste mundo (as classes e o pedido as oficinas "
          << "continuam)";
        diag::error(s.str());
    } else {
        s << "VESTIR: o jeito " << (was + 1) << " (" << wayText(was)
          << ") falhou " << domain::TRAIN_VARIANT_FAILS << " vez(es) -- "
          << "passo a tentar o jeito " << (g_dress.variant + 1) << " ("
          << wayText(g_dress.variant) << ")";
        diag::milestone(s.str());
    }
}

// `piece` is FREE (in no inventory) and is the listed piece of `w`. It
// ends on the guard (true), or in `backTo` / his backpack (false). The
// piece he wore in that place goes into `storeOld` (else his backpack).
bool putOn(Guard& g, Item* piece, const Want& w, Inventory* backTo,
           Inventory* storeOld, const std::string& fromName) {
    Inventory* ginv = g.inv;
    const int way = g_dress.variant;
    if (piece->quantity != 1) {
        piece->quantity = 1;   // one piece (the copy of a stack carries the
                               // stack's count: features/Logistics, 28/07)
    }
    Item* old = occupantOf(g, w);
    Item* oldFree = 0;
    std::string oldName;
    if (old != 0) {
        oldName = nameOf(old->data);
        oldFree = ginv->removeItemDontDestroy_returnsItem(old, 1, true);
        if (oldFree == 0 || ginv->hasItem(oldFree)) {
            // It did not come off: nothing was changed on him.
            giveBack(piece, backTo, ginv, "peca nova");
            std::ostringstream s;
            s << "VESTIR: \"" << oldName << "\" nao saiu de \"" << g.name
              << "\" (" << domain::loadSlotLogName(w.place) << ") -- \""
              << nameOf(w.gd) << "\" nao foi posta";
            diag::milestone(s.str());
            // No way of putting on was tried: it is this pair.
            block(g.key, g_catalogue[static_cast<size_t>(w.index)].sid,
                  ARM_BLOCK_ROUNDS);
            return false;
        }
    }
    applyWay(way, ginv, piece);
    const bool held = ginv->hasItem(piece);
    const bool worn = held && piece->isEquipped;
    if (!held) {
        giveBack(piece, backTo, ginv, "peca nova");
    }
    if (oldFree != 0) {
        if (worn) {
            giveBack(oldFree, storeOld, ginv, "peca antiga");
        } else {
            // The new one did not go on: the old one goes back on him.
            applyWay(way, ginv, oldFree);
            if (!ginv->hasItem(oldFree)) {
                giveBack(oldFree, ginv, storeOld, "peca antiga");
            }
            if (!(ginv->hasItem(oldFree) && oldFree->isEquipped)) {
                std::ostringstream s;
                s << "VESTIR: \"" << oldName << "\" que \"" << g.name
                  << "\" usava (" << domain::loadSlotLogName(w.place)
                  << ") NAO voltou ao corpo dele -- esta na mochila dele ou "
                  << "no Arsenal; ponha de volta a mao";
                diag::error(s.str());
            }
        }
    }
    if (!worn) {
        if (held && !g_dress.proven) {
            std::ostringstream s;
            s << "VESTIR: jeito " << (way + 1) << " -- \"" << nameOf(w.gd)
              << "\" foi para a mochila de \"" << g.name
              << "\", nao para o corpo";
            diag::log(s.str());
        }
        dressFailed(g, w);
        return false;
    }
    const bool first = !g_dress.proven;
    domain::noteOrderResult(g_dress, true);
    if (first) {
        std::ostringstream s;
        s << "VESTIR: PROVADO -- o jeito " << (way + 1) << " ("
          << wayText(way) << ") poe a peca no guarda";
        diag::milestone(s.str());
    }
    std::ostringstream s;
    s << "VESTIR: \"" << g.name << "\" ("
      << domain::guardClassLogName(g.cls) << ") pos \"" << nameOf(w.gd)
      << "\" (" << domain::loadSlotLogName(w.place) << "), vinda de "
      << fromName;
    if (oldFree != 0) {
        s << "; tirou \"" << oldName << "\"";
    }
    diag::milestone(s.str());
    return true;
}

// May this want be tried now? While no way is proven: only a piece any
// race wears, and an empty place when some guard has one to offer.
bool mayTry(const Guard& g, const Want& w, bool emptyFirst) {
    if (w.satisfied || w.place == domain::SLOT_AMMO
        || blocked(g.key, g_catalogue[static_cast<size_t>(w.index)].sid)) {
        return false;
    }
    if (g_dress.proven) {
        return true;
    }
    if (!anyRaceWears(w.gd)) {
        return false;
    }
    return !emptyFirst || occupantOf(g, w) == 0;
}

// Order of the containers for a guard: the Arsenal of his own Quartel,
// another Arsenal, the output of a bench.
int rankOf(const Source& s, const Guard& g) {
    if (s.cb != 0) {
        return 2;
    }
    return !g.home.empty() && s.quartel == g.home ? 0 : 1;
}

std::string sourceText(const Source& s) {
    return std::string(s.cb != 0 ? "a bancada \"" : "o Arsenal \"") + s.name
        + "\"";
}

// What a bench offers, read again every few minutes.
const BenchCrafts& craftsOf(const Source& s) {
    BenchCrafts& bc = g_benchCrafts[s.key];
    if (bc.round != 0 && g_round - bc.round < ARM_CRAFTS_REFRESH) {
        return bc;
    }
    if (!g_craftsRead) {
        g_craftsRead = true;
        diag::milestone("ARSENAL: primeira leitura do que uma bancada "
                        "oferece (CraftingBuilding::getAvailableCrafts) -- "
                        "se o jogo fechar agora, foi aqui");
        diag::flush();
    }
    const bool firstRead = bc.round == 0;
    bc.round = g_round;
    bc.crafts.clear();
    lektor<GameDataGroup> list;
    s.cb->getAvailableCrafts(list);
    uint32_t n = list.size();
    if (n > ARM_MAX_DATA) {
        n = ARM_MAX_DATA;
    }
    int ours = 0;
    for (uint32_t i = 0; i < n; ++i) {
        GameData* g1 = list[i].g1;
        if (g1 == 0) {
            continue;
        }
        bc.crafts.push_back(std::make_pair(g1, list[i].g2));
        if (indexOf(g1) >= 0) {
            ++ours;
        }
    }
    freeList(list);
    if (firstRead) {
        std::ostringstream t;
        t << "OFICINA \"" << s.name << "\": oferece " << bc.crafts.size()
          << " fabricacao(oes), " << ours << " delas do catalogo de "
          << "equipamento";
        diag::milestone(t.str());
    }
    return bc;
}

} // namespace

void armoryForgetWorld() {
    g_catalogue.clear();
    g_catalogueData.clear();
    g_indexOf.clear();
    g_indexOfSid.clear();
    g_ammoOf.clear();
    g_catalogueBuilt = false;
    g_round = 0;
    g_trips.clear();
    g_blocked.clear();
    g_craftRefused.clear();
    g_noEmptyLogged = false;
    g_benchCrafts.clear();
    g_dress = domain::OrderProof();
    for (int i = 0; i < domain::TRAIN_ORDER_VARIANTS; ++i) {
        g_wayTried[i] = false;
    }
    g_craftsRead = false;
    g_craftTried = false;
    g_craftProven = false;
    g_craftDead = false;
    g_craftFails = 0;
    g_craftOrders = 0;
    g_ownOrders.clear();
    g_queueBlindLogged = false;
    g_summary.clear();
    g_view = ArmoryView();
}

const ArmoryView& armoryView() {
    return g_view;
}

const std::vector<CatalogueEntry>& armoryCatalogue() {
    return g_catalogue;
}

bool armoryBusy(const std::string& guardKey) {
    return g_trips.find(guardKey) != g_trips.end();
}

int armoryApplySuggested(int guardClass) {
    guardClass = domain::clampGuardClass(guardClass);
    if (guardClass == domain::CLASS_RECRUIT || g_catalogue.empty()) {
        return 0;
    }
    int set = 0;
    for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
        int pick = -1;
        const std::string want = domain::suggestedName(guardClass, p);
        const int sub = domain::suggestedSub(guardClass, p);
        for (size_t i = 0; i < g_catalogue.size(); ++i) {
            const CatalogueEntry& e = g_catalogue[i];
            domain::EquipKind k;
            k.category = e.category;
            k.sub = e.sub;
            k.body = e.body;
            if (!domain::fitsSlot(k, p)) {
                continue;
            }
            if (!want.empty() && e.name == want) {
                pick = static_cast<int>(i);
                break;   // the suggested piece itself
            }
            // Else a piece of the suggested subcategory: the one the base
            // has most of, then the first by name.
            if (sub != domain::SUB_NONE && e.sub == sub
                && (pick < 0
                    || e.stock > g_catalogue[static_cast<size_t>(pick)]
                                     .stock)) {
                pick = static_cast<int>(i);
            }
        }
        if (pick >= 0) {
            const CatalogueEntry& e = g_catalogue[static_cast<size_t>(pick)];
            core::setLoadout(guardClass, p, e.sid, e.name);
            ++set;
        } else {
            core::setLoadout(guardClass, p, std::string(), std::string());
        }
    }
    // A crossbow in the hands: the bolts are the ones it shoots, whatever
    // the suggestion said.
    for (int p = domain::SLOT_WEAPON; p <= domain::SLOT_SIDEARM; ++p) {
        const std::string ammo = armoryAmmoOf(core::loadoutSid(guardClass, p));
        if (!ammo.empty()) {
            if (core::loadoutSid(guardClass, domain::SLOT_AMMO).empty()) {
                ++set;
            }
            core::setLoadout(
                guardClass, domain::SLOT_AMMO, ammo,
                g_catalogue[static_cast<size_t>(g_indexOfSid[ammo])].name);
            break;
        }
    }
    return set;
}

std::string armoryAmmoOf(const std::string& crossbowSid) {
    std::map<std::string, std::string>::const_iterator it =
        g_ammoOf.find(crossbowSid);
    return it != g_ammoOf.end() ? it->second : std::string();
}

void armoryTick(GameWorld* world) {
    if (!core::runSwitches().garrison || world == 0) {
        return;
    }
    core::CoordMode mode = core::evaluateLifecycle(world, true);
    if (mode != core::MODE_OBSERVE_AND_ACT) {
        return;
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    core::WriteFence fence = core::evaluateWriteFence(world);
    if (!core::writeGateOpen(mode, fence) || !fence.threadsClear) {
        return;   // the next round tries again; nothing is lost
    }
    const HousesView& hv = housesView();
    if (!hv.known) {
        return;   // the houses were not read yet
    }
    TownBase* town = core::activeBase();
    if (town == 0) {
        return;
    }
    if (!g_catalogueBuilt) {
        buildCatalogue(world);
    }
    ++g_round;

    ArmoryView view;
    view.known = true;
    view.observing = adapters::isObserving();
    {
        const PatrolsView& pv = patrolsView();
        view.peace = !(pv.known && (pv.enemies > 0 || pv.reserveCalled));
    }
    for (size_t i = 0; i < g_catalogue.size(); ++i) {
        g_catalogue[i].stock = 0;
        g_catalogue[i].worn = 0;
    }

    const Ogre::Vector3 center = town->getPosition();
    float radius = LS_M0_RADIUS;
    {
        const float tr = town->getRadius();
        if (tr > radius) {
            radius = tr;
        }
    }
    const domain::RoutePoint centre = pointOf(center);

    // ---- 1) The containers: Arsenais and benches ----
    std::set<std::string> quarteis;
    for (size_t i = 0; i < hv.houses.size(); ++i) {
        const HouseLine& h = hv.houses[i];
        if (h.fn == domain::HOUSE_BARRACKS && h.found) {
            quarteis.insert(h.key);
        }
    }
    std::vector<Source> sources;
    std::map<GameData*, int> beingMade;
    {
        lektor<RootObject*> results;
        world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                      ARM_MAX_BUILDINGS, 0);
        for (uint32_t i = 0; i < results.size()
                          && sources.size() < ARM_MAX_SOURCES; ++i) {
            RootObject* o = results[i];
            if (o == 0) {
                continue;
            }
            Building* b = static_cast<Building*>(o);
            if (b->getTown() != town || !adapters::buildingComplete(b)) {
                continue;
            }
            const int cls = static_cast<int>(b->getBuildingClass());
            Source s;
            if (cls == static_cast<int>(BCTYPE_CRAFTING)) {
                ProductionBuilding* pb = b->getProductionBuilding();
                if (pb == 0) {
                    continue;
                }
                s.cb = static_cast<CraftingBuilding*>(pb);
                s.key = adapters::buildingKey(b);
            } else if (cls == static_cast<int>(BCTYPE_STORAGE)) {
                s.key = adapters::buildingKey(b);
                s.quartel = houseOfBuilding(s.key);
                if (s.quartel.empty() || quarteis.count(s.quartel) == 0) {
                    continue;   // a storage outside a Quartel is not ours
                }
            } else {
                continue;
            }
            s.b = b;
            s.inv = b->getInventory();
            s.name = b->getName();
            s.at = pointOf(b->getPosition());
            if (s.cb != 0) {
                ++view.benches;
                // What is in the queue is being made: counted, and not to
                // be taken even if it already lies in the bench.
                const size_t q = s.cb->crafting.size();
                if (q <= ARM_MAX_QUEUE) {
                    s.queue = q;
                    for (size_t k = 0; k < q; ++k) {
                        Item* it = s.cb->crafting[k].item;
                        if (it != 0) {
                            s.skip.insert(it);
                            if (it->data != 0) {
                                ++beingMade[it->data];
                            }
                        }
                    }
                } else {
                    s.queue = ARM_MAX_QUEUE;   // unreadable: taken as full
                }
            } else {
                ++view.arsenals;
            }
            if (s.inv != 0) {
                readInventory(s.inv, &s.skip, s.units, 0);
                for (std::map<GameData*, int>::const_iterator it =
                         s.units.begin();
                     it != s.units.end(); ++it) {
                    const int index = indexOf(it->first);
                    if (index >= 0) {
                        g_catalogue[static_cast<size_t>(index)].stock +=
                            it->second;
                    }
                }
            }
            sources.push_back(s);
        }
        freeList(results);
    }

    // ---- 2) The guards and what each one lacks ----
    for (int c = 0; c < domain::CLASS_COUNT; ++c) {
        for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
            if (c != domain::CLASS_RECRUIT && !core::loadoutSid(c, p).empty()) {
                ++view.classes[c].listed;
            }
        }
    }
    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t n = chars.size();
    if (n > ARM_MAX_CHARS) {
        n = ARM_MAX_CHARS;
    }
    hand sel = pl->selectedCharacter;
    Character* selected = sel.isValid() ? sel.getCharacter() : 0;
    std::vector<Guard> guards;
    std::map<GameData*, int> without;   // guards who need it, by piece
    for (uint32_t i = 0; i < n
                      && static_cast<int>(guards.size()) < ARM_MAX_GUARDS;
         ++i) {
        Character* c = chars[i];
        if (!alive(c)) {
            continue;
        }
        hand h(c);
        if (core::roleOfHand(h) != core::ROLE_GUARD) {
            continue;
        }
        Guard g;
        g.c = c;
        g.inv = c->getInventory();
        if (g.inv == 0) {
            continue;
        }
        g.key = h.toString();
        g.name = c->getName();
        g.home = core::homeOfHand(h);
        g.cls = domain::clampGuardClass(core::guardClassOfHand(h));
        g.locked = core::equipLockedHand(h);
        g.here = pointOf(c->getPosition());
        ArmoryClassLine& line = view.classes[g.cls];
        ++line.guards;
        if (g.locked) {
            ++line.locked;
        }
        std::map<GameData*, int> worn;
        readInventory(g.inv, 0, g.loose, &worn);
        for (std::map<GameData*, int>::const_iterator it = worn.begin();
             it != worn.end(); ++it) {
            const int index = indexOf(it->first);
            if (index >= 0 && !isAmmo(index)) {
                g_catalogue[static_cast<size_t>(index)].worn += it->second;
            }
        }
        if (g.cls != domain::CLASS_RECRUIT) {
            std::map<GameData*, int> wornLeft = worn;
            bool all = true;
            for (int p = 0; p < domain::LOAD_SLOT_COUNT; ++p) {
                const std::string sid = core::loadoutSid(g.cls, p);
                if (sid.empty()) {
                    continue;
                }
                std::map<std::string, int>::const_iterator at =
                    g_indexOfSid.find(sid);
                if (at == g_indexOfSid.end()) {
                    continue;   // not a piece of this game any more
                }
                Want w;
                w.place = p;
                w.index = at->second;
                w.gd = g_catalogueData[static_cast<size_t>(w.index)];
                if (p == domain::SLOT_AMMO) {
                    w.has = g.loose[w.gd] + worn[w.gd];
                    w.satisfied = domain::ammoToFetch(w.has) == 0;
                } else {
                    int& left = wornLeft[w.gd];
                    if (left > 0) {
                        --left;
                        w.satisfied = true;
                    }
                }
                if (!w.satisfied) {
                    all = false;
                    // Asked of the workshops unless he carries it already,
                    // is locked, or it does not go on him.
                    if (!g.locked && !blocked(g.key, sid)
                        && (p == domain::SLOT_AMMO || g.loose[w.gd] == 0)) {
                        ++without[w.gd];
                    }
                }
                g.wants.push_back(w);
            }
            if (all && line.listed > 0) {
                ++line.dressed;
            }
        }
        const bool isSelected = c == selected || pl->isObjectSelected(c);
        g.present = ableNow(c) && !isSelected && !c->isInCombatMode(true, true)
            && domain::withinMinerReach(domain::groundDist2(g.here, centre),
                                        radius);
        if (g.present) {
            CharBody* body = c->getBody();
            if (body != 0 && body->isIdle()) {
                Tasker* action = body->getCurrentAction();
                g.idle = action == 0
                    || static_cast<int>(action->priority)
                           < static_cast<int>(TP_OBEDIENCE);
            }
            // Free for the Arsenal: doing nothing, or doing what the mod
            // itself told him (a patrol, a tower, a training turn, the
            // walk to a container).
            g.forMod = g.idle || !core::patrolOfHand(h).empty()
                || garrisonHolds(g.key) || barracksTrainingByMod(g.key)
                || armoryBusy(g.key);
        }
        guards.push_back(g);
    }

    // ---- 3) Dressing ----
    const bool act = !view.observing && view.peace && !g_dress.dead;
    if (!act) {
        g_trips.clear();   // the patrols and the towers have the guards
    }
    int dressOps = 0;
    int orders = 0;
    if (act) {
        // While no way is proven: one try per round, on an empty place
        // when some guard has one.
        // An empty place counts when its piece can be had (his backpack
        // or a container) and is not put aside for long: a try that failed
        // is waited for (ARM_RETRY_ROUNDS), a guard is not undressed
        // meanwhile.
        bool emptyFirst = false;
        if (!g_dress.proven) {
            bool anyWant = false;
            for (size_t gi = 0; gi < guards.size() && !emptyFirst; ++gi) {
                const Guard& g = guards[gi];
                if (g.locked || !g.present || !g.forMod) {
                    continue;
                }
                for (size_t wi = 0; wi < g.wants.size() && !emptyFirst;
                     ++wi) {
                    const Want& w = g.wants[wi];
                    if (w.satisfied || w.place == domain::SLOT_AMMO
                        || !anyRaceWears(w.gd)
                        || blockLeft(g.key, g_catalogue[static_cast<size_t>(
                                                w.index)].sid)
                               > ARM_RETRY_ROUNDS) {
                        continue;
                    }
                    std::map<GameData*, int>::const_iterator lo =
                        g.loose.find(w.gd);
                    bool canHave = lo != g.loose.end() && lo->second > 0;
                    for (size_t si = 0; si < sources.size() && !canHave;
                         ++si) {
                        std::map<GameData*, int>::const_iterator un =
                            sources[si].units.find(w.gd);
                        canHave = sources[si].inv != 0
                            && un != sources[si].units.end()
                            && un->second > 0;
                    }
                    if (!canHave) {
                        continue;
                    }
                    anyWant = true;
                    emptyFirst = occupantOf(g, w) == 0;
                }
            }
            if (anyWant && !emptyFirst && !g_noEmptyLogged) {
                g_noEmptyLogged = true;
                diag::milestone("VESTIR: nenhum guarda tem um lugar VAZIO "
                                "para a primeira prova -- o jeito de vestir "
                                "vai ser testado trocando uma peca que um "
                                "guarda ja usa (se falhar, a peca antiga "
                                "pode ir para a mochila dele; o log avisa)");
            }
        }
        const int maxDress = g_dress.proven ? ARM_MAX_DRESS : 1;

        // Pass 1: the backpack, and the walks in course.
        for (size_t gi = 0; gi < guards.size(); ++gi) {
            Guard& g = guards[gi];
            std::map<std::string, Trip>::iterator trip = g_trips.find(g.key);
            if (g.locked || !g.present || !g.forMod
                || g.cls == domain::CLASS_RECRUIT) {
                if (trip != g_trips.end()) {
                    g_trips.erase(trip);
                }
                continue;
            }
            // A listed piece he already carries: put on where he stands.
            for (size_t wi = 0; wi < g.wants.size()
                             && dressOps < maxDress && !g_dress.dead; ++wi) {
                Want& w = g.wants[wi];
                if (g.loose[w.gd] <= 0 || !mayTry(g, w, emptyFirst)) {
                    continue;
                }
                Item* piece = findLoose(g.inv, w.gd, 0);
                if (piece == 0) {
                    continue;
                }
                Item* freeP =
                    g.inv->removeItemDontDestroy_returnsItem(piece, 1, true);
                if (freeP == 0) {
                    continue;
                }
                ++dressOps;
                --g.loose[w.gd];
                w.satisfied = putOn(g, freeP, w, 0, 0, "a mochila dele");
            }
            if (trip == g_trips.end()) {
                continue;
            }
            Source* src = 0;
            for (size_t si = 0; si < sources.size(); ++si) {
                if (sources[si].key == trip->second.container) {
                    src = &sources[si];
                    break;
                }
            }
            // What that container still has for him.
            int offers = 0;
            if (src != 0 && src->inv != 0) {
                for (size_t wi = 0; wi < g.wants.size(); ++wi) {
                    const Want& w = g.wants[wi];
                    if (!w.satisfied && src->units[w.gd] > 0
                        && !blocked(g.key, g_catalogue[static_cast<size_t>(
                                               w.index)].sid)) {
                        ++offers;
                    }
                }
            }
            if (offers == 0) {
                g_trips.erase(trip);   // somebody else took it, or it went on
                continue;
            }
            const double d2 = domain::groundDist2(g.here, src->at);
            const double arrive = domain::HAUL_ARRIVE_UNITS;
            const bool arrived = d2 <= arrive * arrive
                || (g.idle && d2 <= 4.0 * arrive * arrive);
            if (arrived) {
                int got = 0;
                for (size_t wi = 0; wi < g.wants.size() && !g_dress.dead;
                     ++wi) {
                    Want& w = g.wants[wi];
                    if (w.satisfied || src->units[w.gd] <= 0) {
                        continue;
                    }
                    if (w.place == domain::SLOT_AMMO) {
                        const int moved = moveUnits(
                            src->inv, g.inv, w.gd,
                            domain::ammoToFetch(w.has), &src->skip);
                        if (moved > 0) {
                            src->units[w.gd] -= moved;
                            w.has += moved;
                            w.satisfied = true;
                            ++got;
                            std::ostringstream s;
                            s << "VESTIR: \"" << g.name << "\" pegou "
                              << moved << " \"" << nameOf(w.gd) << "\" em "
                              << sourceText(*src);
                            diag::milestone(s.str());
                        } else {
                            block(g.key, g_catalogue[static_cast<size_t>(
                                             w.index)].sid,
                                  ARM_BLOCK_ROUNDS);
                        }
                        continue;
                    }
                    if (dressOps >= maxDress || !mayTry(g, w, emptyFirst)) {
                        continue;
                    }
                    Item* piece = findLoose(src->inv, w.gd, &src->skip);
                    Item* freeP = piece != 0
                        ? src->inv->removeItemDontDestroy_returnsItem(
                              piece, 1, true)
                        : 0;
                    if (freeP == 0) {
                        // Else he would wait beside it for ever.
                        block(g.key,
                              g_catalogue[static_cast<size_t>(w.index)].sid,
                              ARM_BLOCK_ROUNDS);
                        std::ostringstream s;
                        s << "VESTIR: " << sourceText(*src) << " nao entregou \""
                          << nameOf(w.gd) << "\" a \"" << g.name << "\" ("
                          << (piece == 0 ? "a peca nao foi achada"
                                         : "o jogo nao a tirou do recipiente")
                          << ") -- desisto por uns "
                          << (ARM_BLOCK_ROUNDS / 6) << " min";
                        diag::milestone(s.str());
                        continue;
                    }
                    ++dressOps;
                    --src->units[w.gd];
                    // The old piece goes into an Arsenal; never into a
                    // bench.
                    w.satisfied = putOn(g, freeP, w, src->inv,
                                        src->cb == 0 ? src->inv : 0,
                                        sourceText(*src));
                    if (w.satisfied) {
                        ++got;
                    }
                }
                // Done here when nothing more of his can be taken this
                // round; else he waits beside it for the next one.
                bool more = false;
                for (size_t wi = 0; wi < g.wants.size() && !more; ++wi) {
                    const Want& w = g.wants[wi];
                    more = !w.satisfied && src->units[w.gd] > 0
                        && w.place != domain::SLOT_AMMO
                        && mayTry(g, w, emptyFirst);
                }
                if (!more || g_dress.dead) {
                    g_trips.erase(trip);
                }
                continue;
            }
            if (g_round - trip->second.since > ARM_TRIP_ROUNDS) {
                std::ostringstream s;
                s << "VESTIR: \"" << g.name << "\" nao chegou a "
                  << sourceText(*src) << " em " << ARM_TRIP_ROUNDS
                  << " rodadas -- desisto por uns "
                  << (ARM_BLOCK_ROUNDS / 6) << " min";
                diag::milestone(s.str());
                for (size_t wi = 0; wi < g.wants.size(); ++wi) {
                    const Want& w = g.wants[wi];
                    if (!w.satisfied && src->units[w.gd] > 0) {
                        block(g.key,
                              g_catalogue[static_cast<size_t>(w.index)].sid,
                              ARM_BLOCK_ROUNDS);
                    }
                }
                g_trips.erase(trip);
                continue;
            }
            // Still walking: what he goes for is his, and he is told again
            // now and then.
            for (size_t wi = 0; wi < g.wants.size(); ++wi) {
                const Want& w = g.wants[wi];
                if (!w.satisfied && w.place != domain::SLOT_AMMO
                    && src->units[w.gd] > 0) {
                    --src->units[w.gd];
                }
            }
            if (g_round - trip->second.lastOrder >= ARM_RESEND_ROUNDS
                && orders < ARM_MAX_ORDERS
                && adapters::emitPreposition(mode, fence, g.c,
                                             vectorOf(src->at))
                       == adapters::EMIT_OK) {
                ++orders;
                trip->second.lastOrder = g_round;
            }
        }

        // Pass 2: new walks. While no way is proven, one guard at a time.
        const size_t maxTrips = g_dress.proven ? ARM_MAX_TRIPS : 1;
        for (size_t gi = 0; gi < guards.size() && !g_dress.dead
                         && g_trips.size() < maxTrips
                         && orders < ARM_MAX_ORDERS; ++gi) {
            Guard& g = guards[gi];
            if (g.locked || !g.present || !g.forMod
                || g.cls == domain::CLASS_RECRUIT
                || g_trips.find(g.key) != g_trips.end()) {
                continue;
            }
            Source* best = 0;
            int bestRank = 0;
            double bestD2 = 0.0;
            const Want* bestWant = 0;
            for (size_t wi = 0; wi < g.wants.size() && best == 0; ++wi) {
                const Want& w = g.wants[wi];
                if (w.satisfied) {
                    continue;
                }
                if (w.place == domain::SLOT_AMMO) {
                    if (blocked(g.key, g_catalogue[static_cast<size_t>(
                                           w.index)].sid)) {
                        continue;
                    }
                } else if (g.loose[w.gd] > 0 || !mayTry(g, w, emptyFirst)) {
                    continue;
                }
                for (size_t si = 0; si < sources.size(); ++si) {
                    Source& s = sources[si];
                    if (s.inv == 0 || s.units[w.gd] <= 0) {
                        continue;
                    }
                    const int rank = rankOf(s, g);
                    const double d2 = domain::groundDist2(g.here, s.at);
                    if (best == 0 || rank < bestRank
                        || (rank == bestRank && d2 < bestD2)) {
                        best = &s;
                        bestRank = rank;
                        bestD2 = d2;
                        bestWant = &w;
                    }
                }
            }
            if (best == 0) {
                continue;
            }
            if (adapters::emitPreposition(mode, fence, g.c,
                                          vectorOf(best->at))
                    != adapters::EMIT_OK) {
                continue;
            }
            ++orders;
            Trip t;
            t.container = best->key;
            t.containerName = best->name;
            t.since = g_round;
            t.lastOrder = g_round;
            g_trips[g.key] = t;
            for (size_t wi = 0; wi < g.wants.size(); ++wi) {
                const Want& w = g.wants[wi];
                if (!w.satisfied && w.place != domain::SLOT_AMMO
                    && best->units[w.gd] > 0) {
                    --best->units[w.gd];
                }
            }
            std::ostringstream s;
            s << "VESTIR: \"" << g.name << "\" ("
              << domain::guardClassLogName(g.cls) << ") vai a "
              << sourceText(*best) << " buscar \"" << nameOf(bestWant->gd)
              << "\" (" << domain::loadSlotLogName(bestWant->place) << ")";
            diag::log(s.str());
        }
    }
    // Guards that are gone: their walks are forgotten.
    for (std::map<std::string, Trip>::iterator it = g_trips.begin();
         it != g_trips.end();) {
        bool have = false;
        for (size_t gi = 0; gi < guards.size() && !have; ++gi) {
            have = guards[gi].key == it->first;
        }
        if (!have) {
            g_trips.erase(it++);
        } else {
            ++it;
        }
    }
    view.fetching = static_cast<int>(g_trips.size());

    // ---- 4) What is missing, and the workshops ----
    Source* orderBench = 0;
    GameData* orderG1 = 0;
    GameData* orderG2 = 0;
    ArmoryMissing orderLine;
    for (size_t i = 0; i < g_catalogue.size(); ++i) {
        GameData* gd = g_catalogueData[i];
        std::map<GameData*, int>::const_iterator w = without.find(gd);
        if (w == without.end() || w->second <= 0) {
            continue;
        }
        const CatalogueEntry& e = g_catalogue[i];
        ArmoryMissing m;
        m.sid = e.sid;
        m.name = e.name;
        m.without = w->second;
        m.stock = e.stock;
        {
            std::map<GameData*, int>::const_iterator bm = beingMade.find(gd);
            m.beingMade = bm != beingMade.end() ? bm->second : 0;
        }
        {
            // The mod's own orders count even when the queue of the bench
            // does not show the piece: each piece that appeared in the
            // base since pays one of them off.
            std::map<GameData*, OwnOrders>::iterator oo = g_ownOrders.find(gd);
            if (oo != g_ownOrders.end()) {
                OwnOrders& own = oo->second;
                if (e.stock > own.stockAt) {
                    const int came = e.sub == domain::SUB_AMMO
                                         ? 1 : e.stock - own.stockAt;
                    own.count -= came;
                }
                own.stockAt = e.stock;
                if (own.count <= 0
                    || g_round - own.round > ARM_OWN_ORDER_ROUNDS) {
                    g_ownOrders.erase(oo);
                } else if (m.beingMade < own.count) {
                    m.beingMade = own.count;
                }
            }
        }
        // Bolts are counted in units: a guard needs AMMO_LOW_UNITS of them.
        const int handOut = e.sub == domain::SUB_AMMO
                                ? e.stock / domain::AMMO_LOW_UNITS : e.stock;
        m.toMake = domain::craftNeed(m.without, handOut, m.beingMade);
        if (m.toMake > 0 && core::craftDemandOn() && !g_craftDead) {
            // The bench that offers it and has the shortest queue.
            Source* bench = 0;
            GameData* g2 = 0;
            for (size_t si = 0; si < sources.size(); ++si) {
                Source& s = sources[si];
                if (s.cb == 0) {
                    continue;
                }
                {
                    std::map<std::string, unsigned long>::iterator rf =
                        g_craftRefused.find(pairKey(s.key, e.sid));
                    if (rf != g_craftRefused.end()) {
                        if (g_round < rf->second) {
                            continue;   // this bench refused it not long ago
                        }
                        g_craftRefused.erase(rf);
                    }
                }
                const BenchCrafts& bc = craftsOf(s);
                for (size_t k = 0; k < bc.crafts.size(); ++k) {
                    if (bc.crafts[k].first == gd) {
                        if (bench == 0 || s.queue < bench->queue) {
                            bench = &s;
                            g2 = bc.crafts[k].second;
                        }
                        break;
                    }
                }
            }
            m.noBench = bench == 0;
            if (bench != 0 && orderBench == 0
                && bench->queue < ARM_BENCH_QUEUE) {
                orderBench = bench;
                orderG1 = gd;
                orderG2 = g2;
                orderLine = m;
            }
        }
        view.missing.push_back(m);
    }
    // One craft order per round.
    if (orderBench != 0 && !view.observing) {
        CraftingBuilding* cb = orderBench->cb;
        if (!g_craftTried) {
            g_craftTried = true;
            diag::milestone("ARSENAL: primeiro pedido a uma bancada "
                            "(CraftingBuilding::_addCraft) -- se o jogo "
                            "fechar agora, foi aqui");
            diag::flush();
        }
        const size_t before = cb->crafting.size();
        YesNoMaybe crit(YesNoMaybe::MAYBE);
        CraftingItem* made = cb->_addCraft(orderG1, orderG2, 0.0f, crit);
        const size_t after = cb->crafting.size();
        std::ostringstream s;
        s << "OFICINA: pedido de \"" << orderLine.name << "\" em \""
          << orderBench->name << "\" (" << orderLine.without
          << " guarda(s) sem a peca, " << orderLine.stock << " na base, "
          << orderLine.beingMade << " sendo feita(s); material: "
          << (orderG2 != 0 ? orderG2->name : std::string("nenhum"))
          << ") -- fila " << before << " -> " << after;
        if (made != 0 && after == before + 1) {
            ++g_craftOrders;
            g_craftFails = 0;
            {
                OwnOrders& own = g_ownOrders[orderG1];
                ++own.count;
                own.stockAt = orderLine.stock;
                own.round = g_round;
            }
            if (!(made->item != 0 && made->item->data == orderG1)
                && !g_queueBlindLogged) {
                g_queueBlindLogged = true;
                diag::milestone("OFICINA: a fila da bancada nao mostra a peca "
                                "pedida -- os pedidos do mod sao contados "
                                "pela memoria do mod, nao pela fila");
            }
            if (!g_craftProven) {
                g_craftProven = true;
                s << " -- PROVADO: o pedido entra na fila da bancada";
            }
            diag::milestone(s.str());
        } else {
            ++g_craftFails;
            if (g_craftRefused.size() > ARM_MAX_BLOCKED) {
                g_craftRefused.clear();
            }
            g_craftRefused[pairKey(orderBench->key, orderLine.sid)] =
                g_round + ARM_BLOCK_ROUNDS;
            s << " -- o pedido NAO entrou na fila";
            if (!g_craftProven) {
                s << " (" << g_craftFails << " de " << ARM_CRAFT_FAILS << ")";
            } else {
                s << "; esta bancada nao e pedida de novo por uns "
                  << (ARM_BLOCK_ROUNDS / 6) << " min";
            }
            diag::milestone(s.str());
            if (g_craftFails >= ARM_CRAFT_FAILS && !g_craftProven) {
                g_craftDead = true;
                diag::error("OFICINA: o pedido a bancada nao funciona neste "
                            "jogo -- o pedido as oficinas fica DESLIGADO "
                            "neste mundo (o que falta continua no menu)");
            }
        }
    }

    // ---- 5) The log: one line when something changes ----
    {
        int withClass = 0, dressed = 0;
        for (int c = 1; c < domain::CLASS_COUNT; ++c) {
            withClass += view.classes[c].guards;
            dressed += view.classes[c].dressed;
        }
        std::ostringstream s;
        s << "ARSENAL: " << withClass << " guarda(s) com classe, " << dressed
          << " com o equipamento padrao inteiro; "
          << view.classes[domain::CLASS_RECRUIT].guards << " recruta(s); "
          << view.arsenals << " recipiente(s) de Arsenal, " << view.benches
          << " bancada(s)";
        if (!view.missing.empty()) {
            s << "; falta:";
            for (size_t i = 0; i < view.missing.size() && i < 6; ++i) {
                const ArmoryMissing& m = view.missing[i];
                s << (i == 0 ? " " : ", ") << m.name << " x" << m.without
                  << " (" << m.stock << " na base, " << m.beingMade
                  << " sendo feita(s)" << (m.noBench ? ", sem bancada" : "")
                  << ")";
            }
            if (view.missing.size() > 6) {
                s << " e mais " << (view.missing.size() - 6);
            }
        }
        if (withClass > 0 && view.arsenals == 0) {
            s << " -- nenhum recipiente dentro de um Quartel: os guardas so "
              << "pegam o que sai das bancadas";
        }
        if (s.str() != g_summary) {
            g_summary = s.str();
            diag::milestone(g_summary);
        }
    }

    view.dressWay = g_dress.variant + 1;
    view.dressProven = g_dress.proven;
    view.dressDead = g_dress.dead;
    view.craftProven = g_craftProven;
    view.craftDead = g_craftDead;
    view.craftOrders = g_craftOrders;
    g_view = view;
}

} // namespace features
} // namespace ls
