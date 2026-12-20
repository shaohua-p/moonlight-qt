// Moonlight Plugin Host - embedded Lua 5.4 sandbox.
//
// Security model (v1):
//  - only base/table/string/math/utf8/coroutine libraries are opened
//  - no io/os/package/debug -> no file system, process or dynamic library access
//  - dofile/loadfile/load removed; plugins receive data through the host API
//  - per-state memory limit (16 MiB) and wall-clock execution budget with a
//    Lua instruction-count hook so a runaway script cannot freeze Moonlight
//  - one lua_State per plugin, so errors can only disable that plugin

#include "lua_runtime.h"
#include "plugin_host.h"
#include "host_bridge.h"

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QtDebug>

#include <cmath>
#include <cstdlib>
#include <cstring>

#include "lua.hpp"

namespace {

constexpr int kMaxJsonDepth = 32;
constexpr int kInstructionCount = 1000;

LuaRuntime* runtimeFromState(lua_State* L)
{
    return *static_cast<LuaRuntime**>(lua_getextraspace(L));
}

void pushJsonValue(lua_State* L, const QJsonValue& value)
{
    switch (value.type()) {
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        lua_pushnil(L);
        break;
    case QJsonValue::Bool:
        lua_pushboolean(L, value.toBool() ? 1 : 0);
        break;
    case QJsonValue::Double: {
        const double d = value.toDouble();
        if (std::isfinite(d) && std::floor(d) == d && d >= -9007199254740992.0 && d <= 9007199254740992.0) {
            lua_pushinteger(L, static_cast<lua_Integer>(d));
        }
        else {
            lua_pushnumber(L, static_cast<lua_Number>(d));
        }
        break;
    }
    case QJsonValue::String: {
        const QByteArray utf8 = value.toString().toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        break;
    }
    case QJsonValue::Array: {
        const QJsonArray array = value.toArray();
        lua_createtable(L, static_cast<int>(array.size()), 0);
        int index = 1;
        for (const QJsonValue& entry : array) {
            pushJsonValue(L, entry);
            lua_rawseti(L, -2, index++);
        }
        break;
    }
    case QJsonValue::Object: {
        const QJsonObject object = value.toObject();
        lua_createtable(L, 0, static_cast<int>(object.size()));
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            const QByteArray key = it.key().toUtf8();
            lua_pushlstring(L, key.constData(), static_cast<size_t>(key.size()));
            pushJsonValue(L, it.value());
            lua_settable(L, -3);
        }
        break;
    }
    }
}

QJsonValue jsonFromLua(lua_State* L, int index, QString* error, int depth = 0);

QJsonValue tableFromLua(lua_State* L, int index, QString* error, int depth)
{
    struct Entry {
        QJsonValue key;
        QJsonValue value;
    };
    QVector<Entry> entries;

    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        const int keyType = lua_type(L, -2);
        QJsonValue key;
        if (keyType == LUA_TSTRING) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -2, &len);
            key = QString::fromUtf8(s, static_cast<int>(len));
        }
        else if (keyType == LUA_TNUMBER && lua_isinteger(L, -2)) {
            key = QJsonValue(static_cast<qint64>(lua_tointeger(L, -2)));
        }
        else {
            *error = QStringLiteral("table keys must be strings or integers");
            lua_pop(L, 2);
            return QJsonValue(QJsonValue::Null);
        }

        const QJsonValue value = jsonFromLua(L, -1, error, depth);
        if (!error->isEmpty()) {
            lua_pop(L, 2);
            return QJsonValue(QJsonValue::Null);
        }
        entries.append({key, value});
        lua_pop(L, 1); // pop value, keep key for next iteration
    }

    bool isArray = !entries.isEmpty();
    QSet<qint64> seen;
    for (const Entry& e : entries) {
        if (!e.key.isDouble()) {
            isArray = false;
            break;
        }
        const double raw = e.key.toDouble();
        const qint64 n = static_cast<qint64>(raw);
        if (raw != static_cast<double>(n) || n < 1 || n > entries.size() || seen.contains(n)) {
            isArray = false;
            break;
        }
        seen.insert(n);
    }

    if (isArray) {
        QJsonArray array;
        for (int i = 1; i <= entries.size(); ++i) {
            array.append(QJsonValue(QJsonValue::Null));
        }
        for (const Entry& e : entries) {
            array[static_cast<int>(e.key.toDouble()) - 1] = e.value;
        }
        return array;
    }

    QJsonObject object;
    for (const Entry& e : entries) {
        QString keyString;
        if (e.key.isString()) {
            keyString = e.key.toString();
        }
        else {
            keyString = QString::number(static_cast<qint64>(e.key.toDouble()));
        }
        object.insert(keyString, e.value);
    }
    return object;
}

QJsonValue jsonFromLua(lua_State* L, int index, QString* error, int depth)
{
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
    case LUA_TNIL:
        return QJsonValue(QJsonValue::Null);
    case LUA_TBOOLEAN:
        return QJsonValue(lua_toboolean(L, index) != 0);
    case LUA_TNUMBER:
        if (lua_isinteger(L, index)) {
            return QJsonValue(static_cast<qint64>(lua_tointeger(L, index)));
        }
        return QJsonValue(static_cast<double>(lua_tonumber(L, index)));
    case LUA_TSTRING: {
        size_t len = 0;
        const char* s = lua_tolstring(L, index, &len);
        return QJsonValue(QString::fromUtf8(s, static_cast<int>(len)));
    }
    case LUA_TTABLE:
        if (depth >= kMaxJsonDepth) {
            *error = QStringLiteral("Lua table nesting is too deep");
            return QJsonValue(QJsonValue::Null);
        }
        return tableFromLua(L, index, error, depth + 1);
    default:
        *error = QStringLiteral("unsupported Lua value type '%1'").arg(QString::fromLatin1(lua_typename(L, lua_type(L, index))));
        return QJsonValue(QJsonValue::Null);
    }
}

bool jsonFromLuaArgument(lua_State* L, int index, QJsonValue* out)
{
    QString error;
    const QJsonValue value = jsonFromLua(L, index, &error, 0);
    if (!error.isEmpty()) {
        lua_pushlstring(L, error.toUtf8().constData(), static_cast<size_t>(error.toUtf8().size()));
        return false;
    }
    *out = value;
    return true;
}

// ---------------------------------------------------------------------------
// moonlight.* C functions
// ---------------------------------------------------------------------------

int logGeneric(lua_State* L, const char* level)
{
    LuaRuntime* rt = runtimeFromState(L);
    const int n = lua_gettop(L);
    QStringList parts;
    for (int i = 1; i <= n; ++i) {
        size_t len = 0;
        const char* s = luaL_tolstring(L, i, &len);
        parts << QString::fromUtf8(s, static_cast<int>(len));
        lua_pop(L, 1); // pop the string produced by luaL_tolstring
    }
    rt->host()->logFromPlugin(rt->pluginId(), QString::fromLatin1(level), parts.join(QLatin1Char(' ')));
    return 0;
}

int luaLogDebug(lua_State* L) { return logGeneric(L, "debug"); }
int luaLogInfo(lua_State* L) { return logGeneric(L, "info"); }
int luaLogWarn(lua_State* L) { return logGeneric(L, "warn"); }
int luaLogError(lua_State* L) { return logGeneric(L, "error"); }

int luaOn(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* event = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (event == nullptr || event[0] == '\0') {
        return luaL_error(L, "moonlight.on: event name must not be empty");
    }
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    // Store the reference through a small helper on the runtime. m_handlers is
    // private, so this function is a friend declared in lua_runtime.h below.
    rt->addHandlerRef(QString::fromUtf8(event), ref);
    lua_pushboolean(L, 1);
    return 1;
}

int luaConfigGet(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* key = luaL_checkstring(L, 1);
    QJsonValue fallback(QJsonValue::Null);
    if (lua_gettop(L) >= 2) {
        QString convError;
        fallback = jsonFromLua(L, 2, &convError, 0);
        if (!convError.isEmpty()) {
            return luaL_error(L, "moonlight.config.get: %s", convError.toUtf8().constData());
        }
    }
    const QJsonValue value = rt->host()->configGet(rt->pluginId(), QString::fromUtf8(key), fallback);
    pushJsonValue(L, value);
    return 1;
}

int luaConfigSet(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* key = luaL_checkstring(L, 1);
    QJsonValue value;
    if (!jsonFromLuaArgument(L, 2, &value)) {
        return luaL_error(L, "moonlight.config.set: table contains unsupported values");
    }
    const bool ok = rt->host()->configSet(rt->pluginId(), QString::fromUtf8(key), value);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int luaSetShortcutRules(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    QString convError;
    const QJsonValue json = jsonFromLua(L, 1, &convError, 0);
    if (!convError.isEmpty() || !json.isObject()) {
        lua_pushnil(L);
        lua_pushfstring(L, "%s", convError.isEmpty() ? "rules spec must be a table" : convError.toUtf8().constData());
        return 2;
    }
    QString error;
    if (!rt->host()->setShortcutRules(rt->pluginId(), json.toObject(), &error)) {
        lua_pushnil(L);
        const QByteArray utf8 = error.toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int luaReleaseModifiers(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    rt->host()->releaseModifiers();
    return 0;
}

int luaIsValidShortcut(lua_State* L)
{
    const char* combo = luaL_checkstring(L, 1);
    lua_pushboolean(L, MoonlightShortcut::parseShortcut(QString::fromUtf8(combo), nullptr, nullptr) ? 1 : 0);
    return 1;
}

// ---- moonlight.host.* (Phase 2 HostBridge) --------------------------------

int luaHostIsConnected(lua_State* L)
{
    lua_pushboolean(L, HostBridge::instance().isConnected() ? 1 : 0);
    return 1;
}

int luaHostCapabilities(lua_State* L)
{
    pushJsonValue(L, QJsonArray::fromStringList(HostBridge::instance().capabilities()));
    return 1;
}

int luaHostConnect(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    QString convError;
    const QJsonValue json = jsonFromLua(L, 1, &convError, 0);
    if (!convError.isEmpty() || !json.isObject()) {
        lua_pushnil(L);
        const QByteArray msg = QByteArrayLiteral("moonlight.host.connect expects a table {host, port, token}");
        lua_pushlstring(L, msg.constData(), static_cast<size_t>(msg.size()));
        return 2;
    }
    const QJsonObject options = json.toObject();
    const QString host = options.value(QStringLiteral("host")).toString();
    const quint16 port = static_cast<quint16>(options.value(QStringLiteral("port")).toInt(47600));
    const QString token = options.value(QStringLiteral("token")).toString();
    QString error;
    if (!HostBridge::instance().connectToAgent(host, port, token, &error)) {
        lua_pushnil(L);
        const QByteArray utf8 = error.toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int luaHostDisconnect(lua_State* L)
{
    Q_UNUSED(L);
    HostBridge::instance().disconnectFromAgent();
    return 0;
}

int luaHostRequest(lua_State* L)
{
    const char* type = luaL_checkstring(L, 1);
    QJsonObject payload;
    if (lua_gettop(L) >= 2 && !lua_isnil(L, 2)) {
        QString convError;
        const QJsonValue json = jsonFromLua(L, 2, &convError, 0);
        if (!convError.isEmpty() || !json.isObject()) {
            return luaL_error(L, "moonlight.host.request: payload must be a table");
        }
        payload = json.toObject();
    }
    QString id;
    if (!HostBridge::instance().sendRequest(QString::fromUtf8(type), payload, &id)) {
        lua_pushnil(L);
        const QByteArray error = HostBridge::instance().lastError().toUtf8();
        lua_pushlstring(L, error.constData(), static_cast<size_t>(error.size()));
        return 2;
    }
    const QByteArray idUtf8 = id.toUtf8();
    lua_pushlstring(L, idUtf8.constData(), static_cast<size_t>(idUtf8.size()));
    return 1;
}

int luaMouseSetMode(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* mode = luaL_checkstring(L, 1);
    bool absolute = false;
    if (std::strcmp(mode, "absolute") == 0) {
        absolute = true;
    }
    else if (std::strcmp(mode, "relative") == 0) {
        absolute = false;
    }
    else {
        return luaL_error(L, "moonlight.mouse.set_mode: expected 'absolute' or 'relative'");
    }
    lua_pushboolean(L, rt->host()->requestMouseMode(absolute) ? 1 : 0);
    return 1;
}

int luaUiPanel(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    QString convError;
    const QJsonValue json = jsonFromLua(L, 1, &convError, 0);
    if (!convError.isEmpty() || !json.isObject()) {
        lua_pushnil(L);
        const QByteArray utf8 = convError.isEmpty() ? QByteArrayLiteral("panel spec must be a table") : convError.toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        return 2;
    }
    QString error;
    if (!rt->host()->setUiPanel(rt->pluginId(), json.toObject(), &error)) {
        lua_pushnil(L);
        const QByteArray utf8 = error.toUtf8();
        lua_pushlstring(L, utf8.constData(), static_cast<size_t>(utf8.size()));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

int luaUiSetValue(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* panelId = luaL_checkstring(L, 1);
    const char* itemId = luaL_checkstring(L, 2);
    QJsonValue value(QJsonValue::Null);
    if (lua_gettop(L) >= 3) {
        QString convError;
        value = jsonFromLua(L, 3, &convError, 0);
        if (!convError.isEmpty()) {
            return luaL_error(L, "moonlight.ui.set_value: %s", convError.toUtf8().constData());
        }
    }
    QString error;
    const bool ok = rt->host()->setPanelValue(rt->pluginId(), QString::fromUtf8(panelId),
                                              QString::fromUtf8(itemId), value, &error);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int luaUiNotify(lua_State* L)
{
    LuaRuntime* rt = runtimeFromState(L);
    const char* level = luaL_checkstring(L, 1);
    const char* text = luaL_checkstring(L, 2);
    rt->host()->notifyFromPlugin(rt->pluginId(), QString::fromUtf8(level), QString::fromUtf8(text));
    return 0;
}

void registerMoonlight(lua_State* L)
{
    lua_newtable(L); // moonlight

    lua_newtable(L); // moonlight.log
    lua_pushcfunction(L, luaLogDebug); lua_setfield(L, -2, "debug");
    lua_pushcfunction(L, luaLogInfo); lua_setfield(L, -2, "info");
    lua_pushcfunction(L, luaLogWarn); lua_setfield(L, -2, "warn");
    lua_pushcfunction(L, luaLogError); lua_setfield(L, -2, "error");
    lua_setfield(L, -2, "log");

    lua_newtable(L); // moonlight.config
    lua_pushcfunction(L, luaConfigGet); lua_setfield(L, -2, "get");
    lua_pushcfunction(L, luaConfigSet); lua_setfield(L, -2, "set");
    lua_setfield(L, -2, "config");

    lua_newtable(L); // moonlight.input
    lua_pushcfunction(L, luaSetShortcutRules); lua_setfield(L, -2, "set_shortcut_rules");
    lua_pushcfunction(L, luaReleaseModifiers); lua_setfield(L, -2, "release_modifiers");
    lua_pushcfunction(L, luaIsValidShortcut); lua_setfield(L, -2, "is_valid_shortcut");
    lua_setfield(L, -2, "input");

    lua_newtable(L); // moonlight.host
    lua_pushcfunction(L, luaHostIsConnected); lua_setfield(L, -2, "is_connected");
    lua_pushcfunction(L, luaHostCapabilities); lua_setfield(L, -2, "capabilities");
    lua_pushcfunction(L, luaHostConnect); lua_setfield(L, -2, "connect");
    lua_pushcfunction(L, luaHostDisconnect); lua_setfield(L, -2, "disconnect");
    lua_pushcfunction(L, luaHostRequest); lua_setfield(L, -2, "request");
    lua_setfield(L, -2, "host");

    lua_newtable(L); // moonlight.mouse
    lua_pushcfunction(L, luaMouseSetMode); lua_setfield(L, -2, "set_mode");
    lua_setfield(L, -2, "mouse");

    lua_newtable(L); // moonlight.ui
    lua_pushcfunction(L, luaUiPanel); lua_setfield(L, -2, "panel");
    lua_pushcfunction(L, luaUiSetValue); lua_setfield(L, -2, "set_value");
    lua_pushcfunction(L, luaUiNotify); lua_setfield(L, -2, "notify");
    lua_setfield(L, -2, "ui");

    lua_pushcfunction(L, luaOn); lua_setfield(L, -2, "on");

    lua_pushstring(L, "1.0"); lua_setfield(L, -2, "api_version");

    lua_setglobal(L, "moonlight");
}

} // namespace

// ---------------------------------------------------------------------------
// LuaRuntime
// ---------------------------------------------------------------------------

void* LuaRuntime::allocator(void* ud, void* ptr, size_t osize, size_t nsize)
{
    MemoryState* mem = static_cast<MemoryState*>(ud);
    if (nsize == 0) {
        if (ptr != nullptr) {
            mem->used -= osize;
            std::free(ptr);
        }
        return nullptr;
    }

    if (ptr == nullptr) {
        if (mem->used + nsize > mem->limit) {
            return nullptr;
        }
        void* p = std::malloc(nsize);
        if (p != nullptr) {
            mem->used += nsize;
        }
        return p;
    }

    if (nsize > osize && mem->used + (nsize - osize) > mem->limit) {
        return nullptr;
    }
    void* p = std::realloc(ptr, nsize);
    if (p == nullptr) {
        return nullptr;
    }
    if (nsize >= osize) {
        mem->used += nsize - osize;
    }
    else {
        mem->used -= osize - nsize;
    }
    return p;
}

void LuaRuntime::instructionHook(lua_State* L, lua_Debug*)
{
    LuaRuntime* rt = runtimeFromState(L);
    if (rt == nullptr || !rt->m_budgetActive) {
        return;
    }
    if (std::chrono::steady_clock::now() > rt->m_deadline) {
        rt->m_timedOut = true;
        luaL_error(L, "%s", "script execution time limit exceeded");
    }
}

LuaRuntime* LuaRuntime::fromState(lua_State* L)
{
    return runtimeFromState(L);
}

LuaRuntime::LuaRuntime(PluginHost* host, const QString& pluginId)
    : m_pluginId(pluginId), m_host(host)
{
    m_state = lua_newstate(&LuaRuntime::allocator, &m_memory);
    if (m_state == nullptr) {
        m_lastError = QStringLiteral("failed to create Lua state (out of memory)");
        return;
    }

    *static_cast<LuaRuntime**>(lua_getextraspace(m_state)) = this;

    luaL_requiref(m_state, LUA_GNAME, luaopen_base, 1);
    lua_pop(m_state, 1);
    luaL_requiref(m_state, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(m_state, 1);
    luaL_requiref(m_state, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(m_state, 1);
    luaL_requiref(m_state, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(m_state, 1);
    luaL_requiref(m_state, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(m_state, 1);
    luaL_requiref(m_state, LUA_COLIBNAME, luaopen_coroutine, 1);
    lua_pop(m_state, 1);

    // Remove functions that could escape the sandbox or load code from disk.
    lua_pushnil(m_state); lua_setglobal(m_state, "dofile");
    lua_pushnil(m_state); lua_setglobal(m_state, "loadfile");
    lua_pushnil(m_state); lua_setglobal(m_state, "load");
    lua_pushnil(m_state); lua_setglobal(m_state, "require");
    lua_pushnil(m_state); lua_setglobal(m_state, "warn");

    // Redirect print() into our plugin log instead of stdout.
    lua_pushcfunction(m_state, luaLogInfo);
    lua_setglobal(m_state, "print");

    registerMoonlight(m_state);

    lua_sethook(m_state, &LuaRuntime::instructionHook, LUA_MASKCOUNT, kInstructionCount);
}

LuaRuntime::~LuaRuntime()
{
    if (m_state != nullptr) {
        lua_close(m_state);
        m_state = nullptr;
    }
}

void LuaRuntime::beginBudget(int budgetMs)
{
    m_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMs);
    m_budgetActive = true;
    m_timedOut = false;
}

void LuaRuntime::endBudget()
{
    m_budgetActive = false;
}

bool LuaRuntime::runProtected(int nargs, int nresults, QString* error)
{
    const int status = lua_pcall(m_state, nargs, nresults, 0);
    if (status != LUA_OK) {
        size_t len = 0;
        const char* s = lua_tolstring(m_state, -1, &len);
        QString message;
        if (s != nullptr) {
            message = QString::fromUtf8(s, static_cast<int>(len));
        }
        else {
            message = QStringLiteral("unknown Lua error");
        }
        lua_pop(m_state, 1);
        if (error) {
            *error = message;
        }
        return false;
    }
    return true;
}

bool LuaRuntime::loadFile(const QString& path, QString* error)
{
    if (m_state == nullptr) {
        if (error) *error = m_lastError;
        return false;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("unable to open '%1': %2").arg(path, file.errorString());
        return false;
    }
    const QByteArray data = file.readAll();
    const QByteArray chunkName = QByteArrayLiteral("@") + path.toUtf8();

    if (luaL_loadbufferx(m_state, data.constData(), static_cast<size_t>(data.size()),
                         chunkName.constData(), "t") != LUA_OK) {
        size_t len = 0;
        const char* s = lua_tolstring(m_state, -1, &len);
        if (error) *error = QString::fromUtf8(s, static_cast<int>(len));
        lua_pop(m_state, 1);
        return false;
    }

    beginBudget(2000);
    const bool ok = runProtected(0, 0, error);
    endBudget();
    if (!ok) {
        if (error && m_timedOut) {
            *error = QStringLiteral("plugin initialization timed out");
        }
        return false;
    }
    return true;
}

bool LuaRuntime::hasHandler(const QString& event) const
{
    const auto it = m_handlers.constFind(event);
    return it != m_handlers.constEnd() && !it.value().isEmpty();
}

bool LuaRuntime::dispatch(const QString& event, const QJsonValue& payload, QString* error)
{
    if (m_state == nullptr) {
        if (error) *error = QStringLiteral("Lua state is not initialized");
        return false;
    }
    const auto it = m_handlers.constFind(event);
    if (it == m_handlers.constEnd()) {
        return true;
    }

    // Copy: a handler may register another handler for the same event.
    const QVector<int> refs = it.value();
    for (int ref : refs) {
        const int top = lua_gettop(m_state);
        lua_rawgeti(m_state, LUA_REGISTRYINDEX, ref);
        if (!lua_isfunction(m_state, -1)) {
            lua_settop(m_state, top);
            continue;
        }
        pushJsonValue(m_state, payload);
        beginBudget(250);
        const bool ok = runProtected(1, 0, error);
        endBudget();
        if (!ok) {
            if (error && m_timedOut) {
                *error = QStringLiteral("plugin handler for '%1' timed out").arg(event);
            }
            lua_settop(m_state, top);
            return false;
        }
        lua_settop(m_state, top);
    }
    return true;
}
