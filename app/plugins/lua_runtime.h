// Moonlight Plugin Host - embedded Lua 5.4 sandbox for a single plugin.

#pragma once

#include <QHash>
#include <QJsonValue>
#include <QString>
#include <QVector>

#include <chrono>

struct lua_State;
struct lua_Debug;
class PluginHost;

class LuaRuntime
{
public:
    LuaRuntime(PluginHost* host, const QString& pluginId);
    ~LuaRuntime();

    LuaRuntime(const LuaRuntime&) = delete;
    LuaRuntime& operator=(const LuaRuntime&) = delete;

    // Load and execute the plugin entry script. Returns false and fills
    // *error if parsing or executing the chunk fails (including timeouts).
    bool loadFile(const QString& path, QString* error);

    // Call all handlers registered with moonlight.on(event, fn) in this
    // plugin. The handler receives a single table with the payload fields.
    // Returns false and fills *error on script error/timeout.
    bool dispatch(const QString& event, const QJsonValue& payload, QString* error);

    bool hasHandler(const QString& event) const;

    // Exposed for the C callbacks implemented in lua_runtime.cpp.
    PluginHost* host() const { return m_host; }
    const QString& pluginId() const { return m_pluginId; }
    void addHandlerRef(const QString& event, int ref) { m_handlers[event].append(ref); }

private:
    struct MemoryState {
        size_t limit;
        size_t used;
    };

    static void* allocator(void* ud, void* ptr, size_t osize, size_t nsize);
    static void instructionHook(lua_State* L, lua_Debug* ar);
    static LuaRuntime* fromState(lua_State* L);

    bool runProtected(int nargs, int nresults, QString* error);
    void beginBudget(int budgetMs);
    void endBudget();

    lua_State* m_state = nullptr;
    MemoryState m_memory{16 * 1024 * 1024, 0};
    QString m_pluginId;
    PluginHost* m_host;
    QHash<QString, QVector<int>> m_handlers;
    std::chrono::steady_clock::time_point m_deadline;
    bool m_budgetActive = false;
    bool m_timedOut = false;
    QString m_lastError;
};
