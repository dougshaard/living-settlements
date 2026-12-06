// Living Settlements — core/Diagnostics.cpp
#include "core/Diagnostics.h"
#include "core/LsConfig.h"

#include <Debug.h> // DebugLog/ErrorLog (KenshiLib)

#include <fstream>
#include <ctime>
#include <cstdio>   // std::rename / std::remove (rotacao do log)

namespace ls {
namespace diag {

namespace {

// Estado do logger. Acesso exclusivo pela main thread (ADR-014); a
// inicialização acontece em startPlugin, antes de qualquer tick.
std::ofstream g_file;
bool g_fileOk = false;

// Last milestones and errors, for the "Diario" page of the menu.
static const size_t RECENT_MAX = 14;
std::vector<std::string> g_recent;

void remember(const std::string& line);

std::string timestamp() {
    // Hora local curta [HH:MM:SS]. time/localtime bastam para a Etapa 0;
    // o relógio de jogo entra quando o snapshot existir (ADR-013).
    std::time_t t = std::time(0);
    std::tm* lt = std::localtime(&t);
    char buf[16];
    if (lt != 0) {
        std::strftime(buf, sizeof(buf), "%H:%M:%S", lt);
        return std::string("[") + buf + "] ";
    }
    return std::string("[--:--:--] ");
}

void writeFile(const std::string& line) {
    if (g_fileOk) {
        // Flush POR LINHA (robustez): um access
        // violation dentro de uma POC mata o processo sem esvaziar o
        // buffer de user-space — e o log e a UNICA evidencia do gate
        // A/B/C (POC-010). O custo de I/O e irrelevante na cadencia da
        // Etapa 0 (rodadas a cada ~10s).
        g_file << timestamp() << line << std::endl;
    }
}

void remember(const std::string& line) {
    if (g_recent.size() >= RECENT_MAX) {
        g_recent.erase(g_recent.begin());
    }
    g_recent.push_back(timestamp() + line);
}

} // namespace

bool init(const std::string& bannerLine) {
    // Rotacao por sessao: preserva a sessao ANTERIOR em <log>.prev e comeca um
    // arquivo LIMPO. O log vivo passa a conter SO a sessao atual -- nao cresce
    // infinito e nao mistura DLLs/runs (evita fatiar por timestamp na mao).
    // rename/remove falham em silencio na 1a vez (arquivo inexistente) -- ok.
    const std::string prev = std::string(LS_LOG_FILE) + ".prev";
    std::remove(prev.c_str());
    std::rename(LS_LOG_FILE, prev.c_str());
    g_file.open(LS_LOG_FILE, std::ios::out | std::ios::trunc);
    g_fileOk = g_file.is_open();
    if (g_fileOk) {
        writeFile("==== " + bannerLine + " ====");
        g_file.flush();
    } else {
        // Sem arquivo: seguimos só com o debug log do RE_Kenshi.
        ErrorLog(std::string(LS_NAME) + ": nao foi possivel abrir " + LS_LOG_FILE);
    }
    DebugLog(std::string(LS_NAME) + ": " + bannerLine);
    return g_fileOk;
}

void log(const std::string& line) {
    writeFile(line);
}

void error(const std::string& line) {
    writeFile(std::string("ERRO: ") + line);
    remember(std::string("ERRO: ") + line);
    ErrorLog(std::string(LS_NAME) + ": " + line);
}

void milestone(const std::string& line) {
    writeFile(line);
    remember(line);
    DebugLog(std::string(LS_NAME) + ": " + line);
}

void flush() {
    if (g_fileOk)
        g_file.flush();
}

const std::vector<std::string>& recentLines() {
    return g_recent;
}

} // namespace diag
} // namespace ls
