// Living Settlements -- features/DevKit.cpp
// Test kit of the dev tools window. See DevKit.h.
//
// API (KenshiLib 0.5.1, Include/kenshi) -- all exported by the game's
// KenshiLib.dll (checked with dumpbin):
//   GameWorld::theFactory                       GameWorld.h:100
//   GameWorld::getObjectsWithinSphere           GameWorld.h:119
//   RootObjectFactory::copyItem(Item*)          RootObjectFactory.h:41
//       proven by the official example KenshiLib_Examples/Dialogue/
//       Dialogue.cpp:307 (copy, set quantity, give).
//   RootObjectFactory::createItem(gd, hand, 0, 0, level, 0)
//                                               RootObjectFactory.h:39
//       NOT proven in the game: used only when nobody holds a unit to copy.
//   RootObjectFactory::createRandomCharacter    RootObjectFactory.h:46
//       NOT proven in the game: the EXPERIMENTAL button.
//   Inventory::addItem(item, qty, drop, destroy) Inventory.h:149
//       proven by the mod's own transport (features/Logistics.cpp).
//   Inventory::getAllItems                      Inventory.h:227
//   Item::quantity / RootObjectBase::data       Item.h:80 / RootObjectBase.h:76
//   PlayerInterface::selectedCharacter, selectedObject (:241), recruit (:116),
//   playerCharacters                            PlayerInterface.h
//   Character::getPlatoon (:583), getAge (:516), getInventory (RootObject.h:77)
//   hand::getCharacter / getBuilding            util/hand.h:49 / :52
#include "features/DevKit.h"
#include "core/Diagnostics.h"
#include "core/LifecycleGate.h"
#include "core/LsConfig.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Character.h>
#include <kenshi/Platoon.h>
#include <kenshi/Faction.h>
#include <kenshi/Town.h>
#include <kenshi/RootObjectFactory.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Building/UseableStuff.h>
#include <kenshi/Building/ProductionBuilding.h>
#include <kenshi/Inventory.h>
#include <kenshi/Item.h>
#include <kenshi/GameData.h>
#include <kenshi/Enums.h>
#include <kenshi/util/hand.h>
#include <kenshi/util/lektor.h>
#include <ogre/OgreVector3.h>

#include <cstdint>
#include <cstdlib>   // free()
#include <algorithm> // std::sort
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace ls {
namespace features {

namespace {

static const uint32_t KIT_MAX_CHARS = 512;
static const uint32_t KIT_MAX_ITEM_SCAN = 512;   // stacks read per inventory
static const size_t   KIT_MAX_ITEMS = 600;       // entries in the list
static const uint32_t KIT_MAX_DATA_SCAN = 20000; // buildings / researches read
static const int      KIT_REFRESH_FRAMES = 30;   // list and target refresh
static const int      KIT_CHUNK = 5;             // units per addItem (as the transport)
static const int      KIT_MAX_QUANTITY = 200;
// The lists are curated by the game's own data (owner, 2026-12-06: "tem
// outros ali que nao fazem sentido"): an item one or two buildings need (a
// cup for a shelf, a sleeping bag) is not a construction material, and a
// crop one research asks for as a sample is not what research is paid with.
static const int      KIT_MIN_BUILDINGS = 3;     // buildings built with it
static const int      KIT_MIN_RESEARCHES = 2;    // researches that cost it

// One item of the list. The pointers are valid ONLY inside the frame that
// filled them: they are never kept across frames.
struct Entry {
    std::string sid, name;
    int         units;
    GameData*   gd;
    Item*       sample;     // a stack somebody holds (0 = none)
    int         groups;     // DevKitGroup bits
    Entry() : units(0), gd(0), sample(0), groups(0) {}
};

// What the GAME DATA says is used to build and to research, read once per
// world. These are definitions (GameData), not objects of the world: they
// live as long as the loaded world does.
struct CatalogueItem {
    GameData* gd;
    int       groups;
};
std::vector<CatalogueItem> g_catalogue;
bool g_catalogueRead = false;

struct Selection {
    Character* character;
    Building*  building;
    Inventory* buildingInv;
    Selection() : character(0), building(0), buildingInv(0) {}
};

DevKitView g_view;
int  g_frames = 0;
bool g_wasOpen = false;

bool        g_giveWanted = false;
std::string g_giveSid;
int         g_giveQty = 0;
bool        g_giveToBuilding = false;
bool        g_cloneWanted = false;

bool entryByName(const Entry& a, const Entry& b) {
    if (a.name != b.name) {
        return a.name < b.name;
    }
    return a.sid < b.sid;
}

void note(std::map<std::string, size_t>& at, std::vector<Entry>& out,
          GameData* gd, int units, Item* sample, int group) {
    if (gd == 0 || gd->stringID.empty()) {
        return;
    }
    std::map<std::string, size_t>::iterator it = at.find(gd->stringID);
    if (it == at.end()) {
        if (out.size() >= KIT_MAX_ITEMS) {
            return;
        }
        Entry e;
        e.sid = gd->stringID;
        e.name = gd->name;
        e.gd = gd;
        out.push_back(e);
        it = at.insert(std::make_pair(e.sid, out.size() - 1)).first;
    }
    Entry& e = out[it->second];
    e.units += units;
    e.groups |= group;
    if (e.sample == 0 && sample != 0) {
        e.sample = sample;
    }
}

void freeList(lektor<GameData*>& list) {
    if (list.stuff != 0) {
        free(list.stuff);
        list.stuff = 0;
        list.count = 0;
        list.maxSize = 0;
    }
}

const Ogre::vector<GameDataReference>::type* refsOf(GameData* owner,
                                                       const char* listName) {
    if (owner == 0) {
        return 0;
    }
    return owner->getReferenceListIfExists(std::string(listName));
}

GameData* targetOf(GameWorld* world, const GameDataReference& ref) {
    return ref.ptr != 0 ? ref.ptr : ref.getPtr(&world->gamedata);
}

// Every record of one type, each one once.
void recordsOf(GameWorld* world, itemType type, std::vector<GameData*>& out) {
    out.clear();
    lektor<GameData*> list;
    world->gamedata.getDataOfType(list, type);
    uint32_t n = list.size();
    if (n > KIT_MAX_DATA_SCAN) {
        n = KIT_MAX_DATA_SCAN;
    }
    std::set<std::string> seen;
    for (uint32_t i = 0; i < n; ++i) {
        GameData* d = list[i];
        if (d != 0 && !d->stringID.empty() && seen.insert(d->stringID).second) {
            out.push_back(d);
        }
    }
    freeList(list);
}

// Adds one to the count of every item the list `listName` of `owner` names.
void countReferences(GameWorld* world, GameData* owner, const char* listName,
                     std::map<GameData*, int>& counts) {
    const Ogre::vector<GameDataReference>::type* refs =
        refsOf(owner, listName);
    if (refs == 0) {
        return;
    }
    std::set<GameData*> once;       // an item named twice counts once
    for (size_t r = 0; r < refs->size(); ++r) {
        GameData* gd = targetOf(world, (*refs)[r]);
        if (gd != 0 && !gd->stringID.empty() && once.insert(gd).second) {
            ++counts[gd];
        }
    }
}

void logGroup(const char* title, int group) {
    std::vector<std::string> names;
    for (size_t i = 0; i < g_catalogue.size(); ++i) {
        if ((g_catalogue[i].groups & group) != 0) {
            names.push_back(g_catalogue[i].gd->name);
        }
    }
    std::sort(names.begin(), names.end());
    std::ostringstream s;
    s << "KIT DE TESTE: " << title << " (" << names.size() << "): ";
    for (size_t i = 0; i < names.size(); ++i) {
        s << (i > 0 ? ", " : "") << names[i];
    }
    diag::log(s.str());
}

// The lists are named by the game's own schema (fcs.def in the game folder):
//   [RESEARCH] enable buildings: BUILDING  "Unlock buildings in the build menu"
//   [RESEARCH] cost: ITEM                  "the cost in resources"
//   [BUILDING] construction: ITEM  "the materials needed to build this building"
//   [BUILDING] functionality: the record of what the building does, with
//              consumes: ITEM  (what its machine is fed with)
// Read from the game files on 2026-12-06: the buildings a research unlocks
// are built with 23 different items, 6 of them in six buildings or more
// (iron plates, building material, steel bars, copper, copper alloy plates,
// electrical components) and 9 in one or two (a cup, a vase, a sleeping
// bag...); researches cost books, AI cores and engineering research, plus
// one sample of a crop each for the farms; and the machines consume 23
// items, water and fuel among them.
void readCatalogue(GameWorld* world) {
    g_catalogue.clear();
    g_catalogueRead = true;
    std::vector<GameData*> researches;
    std::vector<GameData*> buildings;
    recordsOf(world, RESEARCH, researches);
    recordsOf(world, BUILDING, buildings);

    // The buildings the player can come to build, and what research costs.
    std::set<GameData*> unlocked;
    std::map<GameData*, int> costs;
    for (size_t i = 0; i < researches.size(); ++i) {
        countReferences(world, researches[i], "cost", costs);
        const Ogre::vector<GameDataReference>::type* refs =
            refsOf(researches[i], "enable buildings");
        if (refs == 0) {
            continue;
        }
        for (size_t r = 0; r < refs->size(); ++r) {
            GameData* b = targetOf(world, (*refs)[r]);
            if (b != 0) {
                unlocked.insert(b);
            }
        }
    }
    // With no research naming a building (the list did not resolve), every
    // building of the game counts, as before 0.7.1.
    const bool allBuildings = unlocked.empty();

    std::map<GameData*, int> materials;
    std::map<GameData*, int> supplies;
    int counted = 0;
    for (size_t i = 0; i < buildings.size(); ++i) {
        GameData* b = buildings[i];
        if (!allBuildings && unlocked.count(b) == 0) {
            continue;
        }
        ++counted;
        countReferences(world, b, "construction", materials);
        const Ogre::vector<GameDataReference>::type* fns =
            refsOf(b, "functionality");
        if (fns == 0) {
            continue;
        }
        for (size_t f = 0; f < fns->size(); ++f) {
            countReferences(world, targetOf(world, (*fns)[f]), "consumes",
                            supplies);
        }
    }

    std::map<GameData*, int> found;
    for (std::map<GameData*, int>::const_iterator it = materials.begin();
         it != materials.end(); ++it) {
        if (it->second >= KIT_MIN_BUILDINGS) {
            found[it->first] |= KIT_GROUP_BUILD;
        }
    }
    for (std::map<GameData*, int>::const_iterator it = costs.begin();
         it != costs.end(); ++it) {
        if (it->second >= KIT_MIN_RESEARCHES) {
            found[it->first] |= KIT_GROUP_RESEARCH;
        }
    }
    for (std::map<GameData*, int>::const_iterator it = supplies.begin();
         it != supplies.end(); ++it) {
        found[it->first] |= KIT_GROUP_SUPPLY;
    }
    for (std::map<GameData*, int>::const_iterator it = found.begin();
         it != found.end(); ++it) {
        CatalogueItem c;
        c.gd = it->first;
        c.groups = it->second;
        g_catalogue.push_back(c);
    }
    std::ostringstream s;
    s << "KIT DE TESTE: catalogo do jogo lido -- " << buildings.size()
      << " tipo(s) de predio (" << counted
      << (allBuildings ? " contados: nenhuma pesquisa disse que predios "
                         "libera"
                       : " liberados por pesquisa")
      << ") e " << researches.size() << " pesquisa(s); " << materials.size()
      << " itens de obra vistos, " << costs.size() << " de custo de pesquisa, "
      << supplies.size() << " de insumo";
    diag::milestone(s.str());
    logGroup("materiais de construcao (em 3 predios ou mais)", KIT_GROUP_BUILD);
    logGroup("o que paga pesquisa (em 2 pesquisas ou mais)",
             KIT_GROUP_RESEARCH);
    logGroup("insumos que as maquinas consomem", KIT_GROUP_SUPPLY);
    diag::flush();
}

void noteInventory(std::map<std::string, size_t>& at, std::vector<Entry>& out,
                   Inventory* inv) {
    if (inv == 0) {
        return;
    }
    const lektor<Item*>& all = inv->getAllItems();   // a member: not freed
    uint32_t n = all.size();
    if (n > KIT_MAX_ITEM_SCAN) {
        n = KIT_MAX_ITEM_SCAN;
    }
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && it->data != 0 && it->quantity > 0) {
            note(at, out, it->data, it->quantity, it, KIT_GROUP_BASE);
        }
    }
}

int countBySid(Inventory* inv, const std::string& sid) {
    if (inv == 0) {
        return 0;
    }
    const lektor<Item*>& all = inv->getAllItems();
    uint32_t n = all.size();
    if (n > KIT_MAX_ITEM_SCAN) {
        n = KIT_MAX_ITEM_SCAN;
    }
    int total = 0;
    for (uint32_t i = 0; i < n; ++i) {
        Item* it = all[i];
        if (it != 0 && it->data != 0 && it->data->stringID == sid
            && it->quantity > 0) {
            total += it->quantity;
        }
    }
    return total;
}

Selection readSelection(PlayerInterface* pl) {
    Selection s;
    // The character the player has selected (same reading as the transport,
    // which uses it to leave a selected carrier alone).
    hand hc = pl->selectedCharacter;
    if (hc.isValid()) {
        s.character = hc.getCharacter();
    }
    // The last building clicked (same reading as the building panel).
    hand ho = pl->selectedObject;
    if (ho.isValid()) {
        s.building = ho.getBuilding();
        if (s.building != 0) {
            UseableStuff* us = s.building->getUseableStuff();
            s.buildingInv = us != 0 ? us->getInventory() : 0;
        }
    }
    return s;
}

// Everything the base and the squad hold, use or make: the items a test of
// the mod can need. Read around the selected character (or building, or the
// first squad member): the town it stands in, or a fixed radius.
void scan(GameWorld* world, PlayerInterface* pl, const Selection& sel,
          std::vector<Entry>& out) {
    out.clear();
    std::map<std::string, size_t> at;

    lektor<Character*>& chars = pl->playerCharacters;
    uint32_t nc = chars.size();
    if (nc > KIT_MAX_CHARS) {
        nc = KIT_MAX_CHARS;
    }
    Character* anchor = sel.character;
    for (uint32_t i = 0; i < nc && anchor == 0; ++i) {
        if (chars[i] != 0 && !chars[i]->isDead()) {
            anchor = chars[i];
        }
    }

    bool haveCenter = false;
    Ogre::Vector3 center(0, 0, 0);
    float radius = LS_M0_RADIUS * 2.0f;
    if (anchor != 0) {
        TownBase* town = anchor->getCurrentTownLocation();
        if (town != 0) {
            center = town->getPosition();
            const float tr = town->getRadius();
            if (tr > radius) {
                radius = tr;
            }
        } else {
            center = anchor->getPosition();
        }
        haveCenter = true;
    } else if (sel.building != 0) {
        center = sel.building->getPosition();
        haveCenter = true;
    }

    if (haveCenter) {
        lektor<RootObject*> results;
        world->getObjectsWithinSphere(results, center, radius, BUILDING,
                                      LS_M0_MAX_RESULTS, 0);
        for (uint32_t i = 0; i < results.size(); ++i) {
            RootObject* o = results[i];
            if (o == 0) {
                continue;
            }
            Building* b = static_cast<Building*>(o);
            UseableStuff* us = b->getUseableStuff();
            if (us == 0) {
                continue;
            }
            noteInventory(at, out, us->getInventory());
            ProductionBuilding* pb = b->getProductionBuilding();
            if (pb == 0) {
                continue;
            }
            int nci = pb->getNumConsumtionItems();
            if (nci > 64) {
                nci = 64;
            }
            for (int ci = 0; ci < nci; ++ci) {
                StorageBuilding::ConsumptionItem* cit = pb->getConsumtionItems(ci);
                if (cit != 0) {
                    note(at, out, cit->item, 0, 0, KIT_GROUP_BASE);
                }
            }
            note(at, out, pb->getProductionItemData(), 0, 0, KIT_GROUP_BASE);
        }
        if (results.stuff != 0) {
            free(results.stuff);
            results.stuff = 0;
            results.count = 0;
            results.maxSize = 0;
        }
    }
    for (uint32_t i = 0; i < nc; ++i) {
        Character* c = chars[i];
        if (c != 0 && !c->isDead()) {
            noteInventory(at, out, c->getInventory());
        }
    }
    // After the base, so that an item somebody holds already has its sample.
    if (!g_catalogueRead) {
        readCatalogue(world);
    }
    for (size_t i = 0; i < g_catalogue.size(); ++i) {
        note(at, out, g_catalogue[i].gd, 0, 0, g_catalogue[i].groups);
    }
    std::sort(out.begin(), out.end(), entryByName);
}

void publish(const std::vector<Entry>& entries, const Selection& sel) {
    bool changed = g_view.items.size() != entries.size();
    std::vector<DevKitItem> items;
    items.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        DevKitItem d;
        d.sid = entries[i].sid;
        d.name = entries[i].name;
        d.units = entries[i].units;
        d.hasSample = entries[i].sample != 0;
        d.groups = entries[i].groups;
        if (!changed && (g_view.items[i].sid != d.sid
                         || g_view.items[i].units != d.units
                         || g_view.items[i].groups != d.groups
                         || g_view.items[i].hasSample != d.hasSample)) {
            changed = true;
        }
        items.push_back(d);
    }
    const std::string cname = sel.character != 0 ? sel.character->getName()
                                                 : std::string();
    const std::string bname = sel.building != 0 ? sel.building->getName()
                                                : std::string();
    const bool binv = sel.buildingInv != 0;
    if (cname != g_view.characterName || bname != g_view.buildingName
        || binv != g_view.buildingHasInventory) {
        changed = true;
    }
    const bool waiting = g_giveWanted || g_cloneWanted;
    if (waiting != g_view.waiting) {
        changed = true;
    }
    if (changed) {
        g_view.items.swap(items);
        g_view.characterName = cname;
        g_view.buildingName = bname;
        g_view.buildingHasInventory = binv;
        g_view.waiting = waiting;
        ++g_view.revision;
    }
}

void result(const std::string& text) {
    g_view.lastResult = text;
    ++g_view.revision;
    diag::milestone(std::string("KIT DE TESTE: ") + text);
    diag::flush();
}

void doGive(GameWorld* world, const std::vector<Entry>& entries,
            const Selection& sel) {
    const Entry* e = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].sid == g_giveSid) {
            e = &entries[i];
            break;
        }
    }
    if (e == 0) {
        result("o item escolhido nao esta mais na lista -- nada foi dado");
        return;
    }
    Inventory* inv = 0;
    std::string who;
    if (g_giveToBuilding) {
        if (sel.building == 0) {
            result("nenhum predio selecionado -- clique num predio antes");
            return;
        }
        who = sel.building->getName();
        inv = sel.buildingInv;
    } else {
        if (sel.character == 0) {
            result("nenhum personagem selecionado -- selecione um antes");
            return;
        }
        who = sel.character->getName();
        inv = sel.character->getInventory();
    }
    if (inv == 0) {
        result(std::string("\"") + who + "\" nao tem inventario -- nada foi dado");
        return;
    }
    RootObjectFactory* factory = world->theFactory;
    if (factory == 0) {
        result("o jogo nao tem fabrica de objetos agora -- nada foi dado");
        return;
    }
    int want = g_giveQty;
    if (want < 1) {
        want = 1;
    }
    if (want > KIT_MAX_QUANTITY) {
        want = KIT_MAX_QUANTITY;
    }

    // One master copy that never enters an inventory until the last chunk:
    // the stack somebody holds may be merged or freed by the first addItem.
    Item* master = 0;
    const bool fromSample = e->sample != 0;
    if (fromSample) {
        master = factory->copyItem(e->sample);
    } else {
        // Breadcrumb: this call never ran in the game. If the game dies
        // here, this is the last line of the log.
        diag::milestone(std::string("KIT DE TESTE (EXPERIMENTAL): ninguem tem \"")
                        + e->name + "\" para copiar -- criando com createItem");
        diag::flush();
        master = factory->createItem(e->gd, hand(), 0, 0, 0, 0);
    }
    if (master == 0) {
        result(std::string("o jogo nao criou \"") + e->name + "\" -- nada foi dado");
        return;
    }

    const int before = countBySid(inv, e->sid);
    int left = want;
    bool refused = false;
    for (int guard = 0; guard < 64 && left > 0; ++guard) {
        const int chunk = left < KIT_CHUNK ? left : KIT_CHUNK;
        Item* piece = master;
        const bool last = left <= KIT_CHUNK;
        if (!last) {
            piece = factory->copyItem(master);
            if (piece == 0) {
                break;
            }
        }
        // ONE unit in the object, the count in the call. With the count in
        // both places the game gave 9 for 5 (play session of 2026-12-06,
        // 19:30:50 and 19:30:52: "tinha 0, tem 9", "tinha 9, tem 18").
        piece->quantity = 1;
        // dropOnFail = true: what does not fit ends on the ground next to
        // the target instead of in no place at all.
        if (!inv->addItem(piece, chunk, true, false)) {
            refused = true;
            if (last) {
                master = 0;
            }
            break;
        }
        if (last) {
            master = 0;     // it is in the inventory now
        }
        left -= chunk;
    }
    const int after = countBySid(inv, e->sid);
    std::ostringstream s;
    s << "pedi " << want << "x \"" << e->name << "\" para \"" << who
      << "\": tinha " << before << ", tem " << after
      << (fromSample ? "" : " (criado com createItem)");
    if (refused) {
        s << "; o inventario recusou o resto (cheio ou nao aceita o item): "
          << "o que sobrou foi largado no chao ao lado";
    }
    if (master != 0) {
        s << "; 1 copia ficou sem dono (nao entrou em inventario nenhum)";
    }
    result(s.str());
}

void doClone(GameWorld* world, PlayerInterface* pl, const Selection& sel) {
    Character* src = sel.character;
    if (src == 0) {
        result("EXPERIMENTAL clonar: nenhum personagem selecionado");
        return;
    }
    RootObjectFactory* factory = world->theFactory;
    GameData* tpl = src->getGameData();
    Faction* faction = src->getFaction();
    ActivePlatoon* platoon = src->getPlatoon();
    if (factory == 0 || tpl == 0 || faction == 0 || platoon == 0) {
        result("EXPERIMENTAL clonar: faltou fabrica, modelo, faccao ou esquadrao "
               "do personagem -- nada foi criado");
        return;
    }
    const uint32_t before = pl->playerCharacters.size();
    const Ogre::Vector3 pos = src->getPosition();
    const float age = src->getAge();
    {
        std::ostringstream s;
        s << "KIT DE TESTE (EXPERIMENTAL): createRandomCharacter a partir de \""
          << src->getName() << "\" (modelo " << tpl->stringID << ", idade "
          << age << ") -- se o jogo fechar aqui, foi esta chamada";
        diag::milestone(s.str());
        diag::flush();
    }
    RootObject* made = factory->createRandomCharacter(faction, pos, platoon, tpl,
                                                      0, age);
    if (made == 0) {
        result("EXPERIMENTAL clonar: o jogo devolveu nada -- ninguem foi criado");
        return;
    }
    uint32_t after = pl->playerCharacters.size();
    if (after <= before) {
        diag::milestone("KIT DE TESTE (EXPERIMENTAL): o novo personagem nao "
                        "entrou na lista do jogador -- chamando recruit");
        diag::flush();
        pl->recruit(static_cast<Character*>(made), false);
        after = pl->playerCharacters.size();
    }
    std::ostringstream s;
    s << "EXPERIMENTAL clonar: criado \"" << made->getName() << "\"";
    if (after > before) {
        s << "; personagens do jogador: " << before << " -> " << after;
    } else {
        // Seen in the game (2026-12-06): the list of the player grows a
        // moment after the call, so the count here is still the old one.
        s << "; entra no esquadrao em seguida (eram " << before << ")";
    }
    result(s.str());
}

} // namespace

const DevKitView& devKitView() {
    return g_view;
}

void devKitForgetWorld() {
    g_giveWanted = false;
    g_cloneWanted = false;
    g_catalogue.clear();        // definitions of the world that is going away
    g_catalogueRead = false;
    g_view = DevKitView();
    g_view.revision = 1;
    g_frames = 0;
}

void devKitRequestGive(const std::string& sid, int quantity, bool toBuilding) {
    if (sid.empty()) {
        return;
    }
    g_giveWanted = true;
    g_giveSid = sid;
    g_giveQty = quantity;
    g_giveToBuilding = toBuilding;
}

void devKitRequestClone() {
    g_cloneWanted = true;
}

void devKitFrame(GameWorld* world, bool windowOpen) {
    const bool pending = g_giveWanted || g_cloneWanted;
    if (world == 0 || (!windowOpen && !pending)) {
        g_wasOpen = false;
        return;
    }
    // The list is read when the window opens, then every half second or so;
    // a click is tried on every frame until the game allows it.
    const bool justOpened = windowOpen && !g_wasOpen;
    g_wasOpen = windowOpen;
    ++g_frames;
    if (!pending && !justOpened && g_frames < KIT_REFRESH_FRAMES) {
        return;
    }
    g_frames = 0;

    if (core::evaluateLifecycle(world, true) != core::MODE_OBSERVE_AND_ACT) {
        return;     // load, reset or title screen: nothing is read or written
    }
    PlayerInterface* pl = world->player;
    if (pl == 0) {
        return;
    }
    const core::WriteFence fence = core::evaluateWriteFence(world);
    if (!fence.threadsClear) {
        return;     // worker threads are touching inventories: next frame
    }

    const Selection sel = readSelection(pl);
    std::vector<Entry> entries;
    scan(world, pl, sel, entries);

    if (pending) {
        if (!fence.open) {
            // A save is in course: the click keeps waiting.
            publish(entries, sel);
            return;
        }
        if (g_giveWanted) {
            g_giveWanted = false;
            doGive(world, entries, sel);
        }
        if (g_cloneWanted) {
            g_cloneWanted = false;
            doClone(world, pl, sel);
        }
        // What the click changed shows at once.
        const Selection again = readSelection(pl);
        scan(world, pl, again, entries);
        publish(entries, again);
        return;
    }
    publish(entries, sel);
}

} // namespace features
} // namespace ls
