// Living Settlements -- ui/BuildingPanel.cpp
// Painel por predio (teste). ASCII-only. So simbolos verificados:
//   PlayerInterface::selectedObject (hand, 0x248)      PlayerInterface.h:242
//   hand::getBuilding / isValid / toString             hand.h:52/64/38
//   Building::getName / getInstanceID / getPosition / getTown  (padrao das POCs)
//   MyGUI Window/Button createWidgetReal + eventWindowButtonPressed
// Widgets so nos skins PROVADOS (Kenshi_WindowCX/Kenshi_Button1): botoes
// servem de LINHAS DE TEXTO (renderizam legenda; nenhum StaticText a adivinhar).
#include "ui/BuildingPanel.h"
#include "core/Diagnostics.h"
#include "core/Roster.h"
#include "core/SaveState.h"
#include "adapters/BuildingKey.h"

#include <kenshi/GameWorld.h>
#include <kenshi/PlayerInterface.h>
#include <kenshi/Building/Building.h>
#include <kenshi/Town.h>
#include <kenshi/InstanceID.h>
#include <kenshi/util/hand.h>
#include <ogre/OgreVector3.h>

#include <mygui/MyGUI_Gui.h>
#include <mygui/MyGUI_Window.h>
#include <mygui/MyGUI_Button.h>
#include <mygui/MyGUI_Delegate.h>

#include <string>
#include <sstream>

namespace ls {
namespace ui {

namespace {

static const int PB_ROWS = 4;

MyGUI::Window* g_win = 0;
MyGUI::Button* g_row[PB_ROWS] = { 0 };
MyGUI::Button* g_postBtn = 0;
bool           g_built = false;
std::string    g_lastKey;   // predio tratado por ultimo (mostrado OU fechado)
std::string    g_closedKey; // predio que o jogador FECHOU (fica oculto ate ele
                            // selecionar outro) -- conserta o "impossivel fechar"
// Predio em exibicao (p/ o botao de declarar posto agir sem re-ler o mundo).
std::string    g_curKey, g_curName;
float          g_curX = 0, g_curY = 0, g_curZ = 0;
bool           g_curPostOK = false; // predio corrente serve de posto (casa/abrigo)

// Chave estavel do predio: uid quando ha; senao a POSICAO (predios
// estruturais nao tem uid). Mesma regra em todo lugar que identifica predio.
std::string buildingKey(Building* b) {
    return adapters::buildingKey(b);
}

// DICIONARIO RIGIDO (dono, 28/07: "dicionario mais rigido... do que ir por
// classe que pode ser tudo"). Montado sobre sinais NATIVOS mapeados in-game
// (fingerprint), nao por nome (que muda por idioma/mod). Descoberta chave: a
// parte clicavel de CASA e PORTAO e a PORTA (classe=DOOR) -- o que separa os
// dois e o PAI: casa tem pai com INTERIOR; portao tem pai GATEWAY sem interior.
//   casa/abrigo  = SHELL_WITH_INTERIOR, ou DOOR cujo PAI tem interior
//   producao     = getProductionBuilding() != 0   (bancada/maquina/poco/forja)
//   deposito     = getFunctionStuff() != 0 e nao-producao
//   ignora       = WALL/FLUFF/USABLE/LIGHT/TURRET/GATEWAY, porta/portao avulso
enum BuildingKind { LS_IGNORE = 0, LS_DWELLING, LS_PRODUCTION, LS_STORAGE };

BuildingKind classifyBuilding(Building* b) {
    if (b == 0) {
        return LS_IGNORE;
    }
    BuildingClassType cls = b->getBuildingClass();
    // Ruido explicito nunca configura.
    if (cls == BCTYPE_WALL || cls == BCTYPE_FLUFF || cls == BCTYPE_USABLE
        || cls == BCTYPE_LIGHT || cls == BCTYPE_TURRET || cls == BCTYPE_GATEWAY) {
        return LS_IGNORE;
    }
    // Morada: o predio E um shell com interior, OU e a PORTA de um (clicar
    // casa seleciona a porta; o pai e o shell). Porta de PORTAO (pai sem
    // interior) NAO e morada -- fica de fora (achado in-game "Portao").
    if (cls == BCTYPE_SHELL_WITH_INTERIOR || b->hasInterior()) {
        return LS_DWELLING;
    }
    if (cls == BCTYPE_DOOR) {
        Building* par = b->doorParentBuilding();
        return (par != 0 && par != b && par->hasInterior()) ? LS_DWELLING
                                                             : LS_IGNORE;
    }
    // Estacao: producao (prod=1) vence; senao deposito puro (armazem=1).
    if (b->getProductionBuilding() != 0) {
        return LS_PRODUCTION;
    }
    if (b->getFunctionStuff() != 0) {
        return LS_STORAGE;
    }
    return LS_IGNORE;
}

const char* kindLabel(BuildingKind k) {
    switch (k) {
        case LS_DWELLING:   return "MORADA";
        case LS_PRODUCTION: return "PRODUCAO";
        case LS_STORAGE:    return "DEPOSITO";
        default:            return "ignora";
    }
}

// Rotulo curto da classe p/ o log (aprender o mapeamento real jogando: se um
// predio esperado NAO abrir, o log nomeia a classe e ampliamos a lista acima).
const char* classLabel(BuildingClassType t) {
    switch (t) {
        case BCTYPE_FLUFF:               return "FLUFF";
        case BCTYPE_DOOR:                return "DOOR";
        case BCTYPE_USABLE:              return "USABLE";
        case BCTYPE_STORAGE:             return "STORAGE";
        case BCTYPE_PRODUCTION:          return "PRODUCTION";
        case BCTYPE_RESEARCH:            return "RESEARCH";
        case BCTYPE_CRAFTING:            return "CRAFTING";
        case BCTYPE_GATEWAY:             return "GATEWAY";
        case BCTYPE_TURRET:              return "TURRET";
        case BCTYPE_WALL:                return "WALL";
        case BCTYPE_ITEM_FURNACE:        return "ITEM_FURNACE";
        case BCTYPE_LIGHT:               return "LIGHT";
        case BCTYPE_SHELL_WITH_INTERIOR: return "SHELL_INTERIOR";
        case BCTYPE_FARM:                return "FARM";
        default:                         return "?";
    }
}

// (Posto de carregadores = lugar de ESPERA: e MORADA no classifyBuilding
// acima -- casa/abrigo, nao deposito/maquina/portao. Responde o dono 28/07:
// "posso declarar um deposito de combustivel como posto?" -- agora nao.)

// IMPRESSAO DIGITAL do predio -- a base do DICIONARIO RIGIDO que o dono pediu
// (28/07: "dicionario mais rigido pra saber o que e cada coisa, do que ir por
// classe que pode ser tudo"). Class sozinha e ambigua (casa entra como DOOR).
// Combinando sinais NATIVOS do Kenshi -- tem interior? e producao? e armazem?
// designacao? e porta de QUE predio-pai? -- separa casa/deposito/maquina/muro
// sem depender de NOME (que muda por idioma/mod). Logado a cada clique: o
// classificador nasce dessa evidencia colhida jogando, nao de chute.
std::string fingerprint(Building* b) {
    std::ostringstream s;
    s << "classe=" << classLabel(b->getBuildingClass())
      << " interior=" << (b->hasInterior() ? 1 : 0)
      << " prod=" << (b->getProductionBuilding() != 0 ? 1 : 0)
      << " armazem=" << (b->getFunctionStuff() != 0 ? 1 : 0)
      << " desig=" << static_cast<int>(b->getBuildingDesignation())
      << " porta=" << (b->isDoor() ? 1 : 0)
      << " pronto=" << (adapters::buildingComplete(b) ? 1 : 0);
    Building* par = b->doorParentBuilding();
    if (par != 0 && par != b) {
        s << " PAI[" << classLabel(par->getBuildingClass())
          << " interior=" << (par->hasInterior() ? 1 : 0) << "]";
    }
    return s.str();
}

void updatePostButton() {
    if (g_postBtn == 0) {
        return;
    }
    // 3 estados: (1) ja e posto -> remover (sempre, mesmo que a classe
    // surpreenda); (2) candidato (casa/abrigo) -> declarar; (3) deposito/
    // maquina -> nao vira posto, e o painel DIZ por que (nao fica mudo).
    if (!g_curKey.empty() && core::isPost(g_curKey)) {
        g_postBtn->setCaption("** POSTO DE CARREGADORES (remover) **");
    } else if (g_curPostOK) {
        g_postBtn->setCaption("Declarar Posto de Carregadores");
    } else {
        g_postBtn->setCaption("(Posto so em casa/abrigo -- config propria em breve)");
    }
}

void onPostToggle(MyGUI::WidgetPtr /*sender*/) {
    if (g_curKey.empty()) {
        return;
    }
    if (core::isPost(g_curKey)) {
        core::undeclarePost(g_curKey);
    } else if (g_curPostOK) {
        core::declarePost(g_curKey, g_curName, g_curX, g_curY, g_curZ);
    } else {
        return; // deposito/maquina: nao vira posto (o botao ja explica)
    }
    updatePostButton();
}

void onWindowButton(MyGUI::Window* sender, const std::string& button) {
    // Fechar por QUALQUER botao da barra (o skin CX so tem o X). NAO limpar
    // g_lastKey: o predio segue selecionado, e limpar faria o poll reabrir no
    // frame seguinte (bug "impossivel fechar"). Marcar como fechado e sair.
    diag::log(std::string("PAINEL-PREDIO: botao da janela = '") + button + "'");
    if (sender != 0) {
        sender->setVisible(false);
        g_closedKey = g_lastKey;
    }
}

// Cria a janela UMA vez (lazy; a UI do jogo tem que estar de pe). Retorna
// se esta pronta.
bool ensureBuilt() {
    MyGUI::Gui* gui = MyGUI::Gui::getInstancePtr();
    if (gui == 0) {
        return false; // ainda sem GUI (title screen nao construiu)
    }
    if (g_built) {
        // The game destroys its UI when it goes back to the title screen:
        // a window built in the previous session is a dead pointer. Ask
        // MyGUI whether it still exists (MyGUI_Gui.h:104) before using it.
        if (g_win != 0 && gui->findWidgetT("LSBuildingPanel", false) != 0) {
            return true;
        }
        g_built = false;
        g_win = 0;
        for (int i = 0; i < PB_ROWS; ++i) {
            g_row[i] = 0;
        }
        g_postBtn = 0;
        g_closedKey.clear();
        diag::log("PAINEL-PREDIO: a janela da sessao anterior nao existe "
                  "mais -- criada de novo");
    }
    g_win = gui->createWidgetReal<MyGUI::Window>(
        "Kenshi_WindowCX", 0.40f, 0.32f, 0.23f, 0.30f,
        MyGUI::Align::Default, "Window", "LSBuildingPanel");
    g_win->setCaption("Predio");
    g_win->eventWindowButtonPressed += MyGUI::newDelegate(onWindowButton);
    MyGUI::Widget* c = g_win->getClientWidget();
    for (int i = 0; i < PB_ROWS; ++i) {
        g_row[i] = c->createWidgetReal<MyGUI::Button>(
            "Kenshi_Button1", 0.04f, 0.02f + 0.155f * i, 0.92f, 0.135f,
            MyGUI::Align::Default, "");
        g_row[i]->setCaption("");
    }
    // Acao: declarar/remover este predio como Posto de Carregadores. E o 1o
    // edificio ESPECIAL declarado (molde de quartel/hospital futuros).
    g_postBtn = c->createWidgetReal<MyGUI::Button>(
        "Kenshi_Button1", 0.04f, 0.66f, 0.92f, 0.28f,
        MyGUI::Align::Default, "");
    g_postBtn->eventMouseButtonClick += MyGUI::newDelegate(onPostToggle);
    g_win->setVisible(false);
    g_built = true;
    diag::milestone("PAINEL-PREDIO: janela criada (clique um edificio p/ abrir; "
                    "fechavel no X).");
    return true;
}

void showFor(Building* b) {
    if (!ensureBuilt() || b == 0) {
        return;
    }
    std::string name = b->getName();
    std::string uid;
    {
        InstanceID* iid = b->getInstanceID();
        if (iid != 0) {
            uid = iid->uid;
        }
    }
    Ogre::Vector3 p = b->getPosition();

    // Relativo ao centro da base (se o predio pertence a uma town).
    bool haveRel = false;
    Ogre::Vector3 rel(0, 0, 0);
    {
        TownBase* town = b->getTown();
        if (town != 0) {
            Ogre::Vector3 cen = town->getPosition();
            rel = Ogre::Vector3(p.x - cen.x, p.y - cen.y, p.z - cen.z);
            haveRel = true;
        }
    }

    // Guarda o predio corrente p/ o botao de posto agir sem re-ler o mundo.
    g_curKey = buildingKey(b);
    g_curName = name;
    g_curX = p.x; g_curY = p.y; g_curZ = p.z;
    BuildingKind kind = classifyBuilding(b);
    g_curPostOK = (kind == LS_DWELLING); // so MORADA vira posto de carregador

    {
        std::string cap = name.empty() ? std::string("Predio") : name;
        cap += "  ["; cap += kindLabel(kind); cap += "]";
        g_win->setCaption(cap);
    }
    {
        std::ostringstream s; s << "Nome: " << name;
        g_row[0]->setCaption(s.str());
    }
    {
        std::ostringstream s; s << "UID: " << (uid.empty() ? "(o jogo nao deu uid)" : uid);
        g_row[1]->setCaption(s.str());
    }
    {
        std::ostringstream s;
        s << "Mundo x/y/z: " << static_cast<int>(p.x) << " / "
          << static_cast<int>(p.y) << " / " << static_cast<int>(p.z);
        g_row[2]->setCaption(s.str());
    }
    {
        std::ostringstream s;
        if (haveRel) {
            s << "Na base dx/dz: " << static_cast<int>(rel.x) << " / "
              << static_cast<int>(rel.z) << " (dy " << static_cast<int>(rel.y) << ")";
        } else {
            s << "Na base: (predio sem town)";
        }
        g_row[3]->setCaption(s.str());
    }
    updatePostButton();
    g_win->setVisible(true);

    std::ostringstream log;
    log << "PAINEL-PREDIO: abrindo \"" << name << "\" uid=" << uid << " mundo=("
        << static_cast<int>(p.x) << "," << static_cast<int>(p.y) << ","
        << static_cast<int>(p.z) << ")";
    diag::milestone(log.str());
    // Impressao digital p/ o dicionario rigido (o dono clica; a evidencia vem).
    diag::milestone(std::string("PAINEL-PREDIO fp: ") + fingerprint(b));
    diag::flush();
}

} // namespace

void pollBuildingSelection(GameWorld* world) {
    if (world == 0 || world->player == 0) {
        return;
    }
    // Dono, 06/12: a janela a cada clique num predio atrapalha. So abre se
    // estiver ligada em Ajustes; desligada, nada e lido nem lembrado, e ao
    // ligar o predio selecionado abre na hora.
    if (!core::buildingPanelOnClick()) {
        g_lastKey.clear();
        return;
    }
    // selectedObject = ultimo objeto clicado (char/item/predio). getBuilding()
    // != 0 so quando e predio. Leitura barata por frame; agir so na MUDANCA.
    hand sel = world->player->selectedObject;
    if (!sel.isValid()) {
        return;
    }
    Building* b = sel.getBuilding();
    if (b == 0) {
        return; // clique nao foi num predio -> nada a fazer (janela fica)
    }
    // CHAVE de identidade do predio (uid; senao posicao -- estruturais nao tem
    // uid). Mesma regra do buildingKey usado ao declarar posto.
    std::string key = buildingKey(b);
    if (key == g_lastKey) {
        return; // mesmo predio ja tratado (mostrado, fechado ou ignorado)
    }
    g_lastKey = key;

    // FILTRO (dono, 28/07): so CONSTRUCAO VALIDA abre o painel, decidido pelo
    // DICIONARIO RIGIDO (classifyBuilding): MORADA/PRODUCAO/DEPOSITO abrem;
    // muro/mobilia/luz/torre/portao/porta-avulsa (LS_IGNORE) nao. Descoberta
    // chave (in-game 28/07): casa e PORTAO ambos entram como DOOR -- o que os
    // separa e o PAI (casa=pai com interior, portao=pai GATEWAY). Excecao:
    // predio JA declarado como posto sempre abre -- p/ poder REMOVER mesmo que
    // a categoria surpreenda. Log nomeia classe + categoria: se um predio
    // esperado nao abrir, o log diz os dois e a gente ajusta o dicionario.
    BuildingKind kind = classifyBuilding(b);
    if (!core::isPost(key) && kind == LS_IGNORE) {
        std::ostringstream s;
        s << "PAINEL-PREDIO: ignorado \"" << b->getName() << "\" classe="
          << classLabel(b->getBuildingClass()) << " (dic=" << kindLabel(kind)
          << ") -- nao e construcao configuravel";
        diag::log(s.str());
        // Chegar aqui = predio DIFERENTE selecionado (key != g_lastKey ja
        // garantido acima). Entao o predio recem-fechado deixou de ser a
        // selecao ativa -- esquece a memoria de fechado (senao clicar um
        // muro entre fechar a casa e re-abri-la travava a reabertura; achado
        // de revisao 28/07). O caso "mesmo predio" segue barrado la em cima.
        g_closedKey.clear();
        return; // deixa a janela atual como esta (igual a clicar char/item)
    }

    if (key == g_closedKey) {
        return; // este e o predio que voce fechou e ainda esta selecionado
    }
    g_closedKey.clear(); // outro predio valido -> esquece a memoria de fechado
    showFor(b);
}

} // namespace ui
} // namespace ls
