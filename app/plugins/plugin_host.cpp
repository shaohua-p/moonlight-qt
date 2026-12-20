#include "plugin_host.h"
#include "lua_runtime.h"

#ifdef Q_OS_WIN
#include "input_hook_win.h"
#endif

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

using namespace MoonlightShortcut;

namespace {

const char* kSupportedUiTypes[] = {
    "status", "toggle", "select", "number", "slider", "text", "list", "keybind", "button",
};

bool isSupportedUiType(const QString& type)
{
    for (const char* t : kSupportedUiTypes) {
        if (type == QLatin1String(t)) {
            return true;
        }
    }
    return false;
}

QString scalarToString(const QJsonValue& value)
{
    if (value.isString()) return value.toString();
    if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) return QString::number(value.toDouble());
    return QString();
}

} // namespace

PluginHost& PluginHost::instance()
{
    static PluginHost host;
    return host;
}

PluginHost::~PluginHost() = default;

QString PluginHost::configDirectory() const
{
    return m_configDir;
}

QString PluginHost::pluginConfigPath(const QString& id) const
{
    return m_configDir + QStringLiteral("/config/") + id + QStringLiteral(".json");
}

void PluginHost::initialize()
{
    if (m_initialized) {
        return;
    }
    m_initialized = true;

    connect(this, &PluginHost::pluginsChanged, this, &PluginHost::refreshHud, Qt::UniqueConnection);

    m_configDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                  QStringLiteral("/plugins");
    // Test hook: keep automated tests away from the user's real plugin config.
    const QString configOverride = qEnvironmentVariable("MOONLIGHT_PLUGIN_CONFIG_DIR");
    if (!configOverride.isEmpty()) {
        m_configDir = QDir::cleanPath(configOverride);
    }
    QDir().mkpath(m_configDir + QStringLiteral("/config"));

    // Resolve the plugin directory. Priority:
    //   1. MOONLIGHT_PLUGIN_DIR environment variable (development / tests)
    //   2. <application dir>/plugins                   (packaged build)
    //   3. <current working dir>/plugins               (running from repo root)
    QString dir = qEnvironmentVariable("MOONLIGHT_PLUGIN_DIR");
    if (dir.isEmpty()) {
        const QString appCandidate = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("plugins"));
        const QString cwdCandidate = QDir(QDir::currentPath()).absoluteFilePath(QStringLiteral("plugins"));
        if (QDir(appCandidate).exists()) {
            dir = appCandidate;
        }
        else if (QDir(cwdCandidate).exists()) {
            dir = cwdCandidate;
        }
        else {
            dir = appCandidate;
        }
    }
    m_pluginDirectory = QDir::cleanPath(dir);
    qInfo().noquote() << "PluginHost: plugin directory" << m_pluginDirectory
                      << "config directory" << m_configDir;

    discoverPlugins();

    for (auto& plugin : m_plugins) {
        if (plugin->enabled) {
            loadRuntime(*plugin);
        }
    }

    rebuildShortcutTable();
    emit pluginsChanged();
}

void PluginHost::shutdown()
{
    for (auto& plugin : m_plugins) {
        unloadRuntime(*plugin);
    }
    m_shortcutRules = ShortcutRuleSet();
#ifdef Q_OS_WIN
    InputHookWin::instance().setRuleSet(m_shortcutRules);
    InputHookWin::instance().setActive(false, nullptr);
#endif
    m_initialized = false;
}

void PluginHost::discoverPlugins()
{
    m_plugins.clear();

    // Read host-side enabled overrides. Plugin-owned configuration lives in
    // config/<id>.json and is managed by the plugin through moonlight.config.
    QHash<QString, bool> enabledOverrides;
    QFile stateFile(m_configDir + QStringLiteral("/state.json"));
    if (stateFile.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(stateFile.readAll());
        if (doc.isObject()) {
            const QJsonObject enabledObj = doc.object().value(QStringLiteral("enabled")).toObject();
            for (auto it = enabledObj.constBegin(); it != enabledObj.constEnd(); ++it) {
                if (it.value().isBool()) {
                    enabledOverrides.insert(it.key(), it.value().toBool());
                }
            }
        }
    }

    QDir pluginDir(m_pluginDirectory);
    if (!pluginDir.exists()) {
        qInfo().noquote() << "PluginHost: plugin directory does not exist:" << m_pluginDirectory;
        return;
    }

    const QStringList entries = pluginDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& entry : entries) {
        const QString directory = pluginDir.absoluteFilePath(entry);
        auto plugin = std::make_unique<Plugin>();
        plugin->directory = directory;
        if (!readManifest(directory, plugin.get())) {
            qWarning().noquote() << "PluginHost: skipping invalid plugin directory" << directory;
            continue;
        }

        if (findPlugin(plugin->id) >= 0) {
            qWarning().noquote() << "PluginHost: duplicate plugin id" << plugin->id << "at" << directory;
            continue;
        }

        // Load per-plugin config from config/<id>.json
        QFile configFile(pluginConfigPath(plugin->id));
        if (configFile.open(QIODevice::ReadOnly)) {
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(configFile.readAll(), &parseError);
            if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
                plugin->config = doc.object();
            }
            else {
                qWarning().noquote() << "PluginHost: ignoring invalid config for" << plugin->id
                                     << ":" << parseError.errorString();
            }
        }

        plugin->enabled = enabledOverrides.contains(plugin->id)
                            ? enabledOverrides.value(plugin->id)
                            : plugin->defaultEnabled;
        m_plugins.push_back(std::move(plugin));
    }

    qInfo().noquote() << "PluginHost: discovered" << m_plugins.size() << "plugin(s)";
}

bool PluginHost::readManifest(const QString& directory, Plugin* out)
{
    QFile file(QDir(directory).absoluteFilePath(QStringLiteral("manifest.json")));
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning().noquote() << "PluginHost: no manifest.json in" << directory;
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning().noquote() << "PluginHost: invalid manifest in" << directory << ":" << parseError.errorString();
        return false;
    }
    const QJsonObject manifest = doc.object();

    const QString apiVersion = manifest.value(QStringLiteral("apiVersion")).toString(QStringLiteral("1.0"));
    if (apiVersion != QLatin1String("1.0")) {
        qWarning().noquote() << "PluginHost: unsupported apiVersion" << apiVersion << "in" << directory;
        return false;
    }

    out->id = manifest.value(QStringLiteral("id")).toString(QDir(directory).dirName());
    static const QRegularExpression idPattern(QStringLiteral("^[a-z0-9][a-z0-9._-]*$"));
    if (!idPattern.match(out->id).hasMatch()) {
        qWarning().noquote() << "PluginHost: invalid plugin id" << out->id;
        return false;
    }

    out->name = manifest.value(QStringLiteral("name")).toString(out->id);
    out->version = manifest.value(QStringLiteral("version")).toString(QStringLiteral("0.0.0"));
    out->description = manifest.value(QStringLiteral("description")).toString();
    out->defaultEnabled = manifest.value(QStringLiteral("defaultEnabled")).toBool(true);
    out->requiresHostAgent = manifest.value(QStringLiteral("requiresHostAgent")).toBool(false);

    const QString entry = manifest.value(QStringLiteral("entry")).toString(QStringLiteral("main.lua"));
    out->entryPath = QDir(directory).absoluteFilePath(entry);
    if (!QFileInfo::exists(out->entryPath)) {
        qWarning().noquote() << "PluginHost: entry script not found for" << out->id << ":" << out->entryPath;
        return false;
    }

    const QJsonArray capabilities = manifest.value(QStringLiteral("capabilities")).toArray();
    for (const QJsonValue& capability : capabilities) {
        if (capability.isString()) {
            out->capabilities << capability.toString();
        }
    }
    return true;
}

void PluginHost::loadRuntime(Plugin& plugin)
{
    plugin.error.clear();
    plugin.hasRules = false;
    plugin.rules = ShortcutRuleSet();
    plugin.panelSchema = QJsonObject();
    plugin.runtime.reset();

    plugin.runtime = std::make_unique<LuaRuntime>(this, plugin.id);
    plugin.state = QStringLiteral("running");

    QString error;
    if (!plugin.runtime->loadFile(plugin.entryPath, &error)) {
        plugin.state = QStringLiteral("error");
        plugin.error = error;
        plugin.runtime.reset();
        plugin.hasRules = false;
        plugin.panelSchema = QJsonObject();
        qWarning().noquote() << "PluginHost: failed to load plugin" << plugin.id << ":" << error;
        return;
    }

    qInfo().noquote() << "PluginHost: loaded plugin" << plugin.id << "v" + plugin.version;
}

void PluginHost::unloadRuntime(Plugin& plugin)
{
    plugin.runtime.reset();
    plugin.state = QStringLiteral("disabled");
    plugin.error.clear();
    plugin.hasRules = false;
    plugin.rules = ShortcutRuleSet();
    plugin.panelSchema = QJsonObject();
}

int PluginHost::findPlugin(const QString& id) const
{
    for (size_t i = 0; i < m_plugins.size(); ++i) {
        if (m_plugins[i]->id == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

QVariantList PluginHost::plugins() const
{
    QVariantList list;
    for (const auto& ptr : m_plugins) {
        const Plugin& p = *ptr;
        QVariantMap map;
        map.insert(QStringLiteral("id"), p.id);
        map.insert(QStringLiteral("name"), p.name);
        map.insert(QStringLiteral("version"), p.version);
        map.insert(QStringLiteral("description"), p.description);
        map.insert(QStringLiteral("enabled"), p.enabled);
        map.insert(QStringLiteral("state"), p.state);
        map.insert(QStringLiteral("error"), p.error);
        map.insert(QStringLiteral("capabilities"), p.capabilities);
        map.insert(QStringLiteral("panel"), p.panelSchema.toVariantMap());
        list.append(map);
    }
    return list;
}

void PluginHost::setPluginEnabled(const QString& id, bool enabled)
{
    const int idx = findPlugin(id);
    if (idx < 0) {
        return;
    }
    Plugin& plugin = *m_plugins[idx];
    if (plugin.enabled == enabled) {
        return;
    }
    plugin.enabled = enabled;
    saveEnabledState();

    if (enabled) {
        loadRuntime(plugin);
    }
    else {
        unloadRuntime(plugin);
    }

    rebuildShortcutTable();
    emit pluginsChanged();
}

void PluginHost::faultPlugin(int index, const QString& error)
{
    if (index < 0 || index >= static_cast<int>(m_plugins.size())) {
        return;
    }
    Plugin& plugin = *m_plugins[index];
    qWarning().noquote() << "PluginHost: disabling plugin" << plugin.id << "after script error:" << error;
    plugin.state = QStringLiteral("error");
    plugin.error = error;
    plugin.hasRules = false;
    plugin.rules = ShortcutRuleSet();
    plugin.runtime.reset();
    rebuildShortcutTable();
    emit pluginsChanged();
}

void PluginHost::dispatchToPlugin(int index, const QString& event, const QJsonValue& payload)
{
    if (index < 0 || index >= static_cast<int>(m_plugins.size())) {
        return;
    }
    Plugin& plugin = *m_plugins[index];
    if (plugin.state != QLatin1String("running") || !plugin.runtime) {
        return;
    }
    if (!plugin.runtime->hasHandler(event)) {
        return;
    }

    QString error;
    if (!plugin.runtime->dispatch(event, payload, &error)) {
        faultPlugin(index, error);
    }
}

int PluginHost::dispatchEvent(const QString& event, const QJsonValue& payload)
{
    int count = 0;
    for (int i = 0; i < static_cast<int>(m_plugins.size()); ++i) {
        Plugin& plugin = *m_plugins[i];
        if (plugin.state != QLatin1String("running") || !plugin.runtime) {
            continue;
        }
        if (!plugin.runtime->hasHandler(event)) {
            continue;
        }
        QString error;
        if (!plugin.runtime->dispatch(event, payload, &error)) {
            faultPlugin(i, error);
        }
        else {
            ++count;
        }
    }
    return count;
}

QJsonValue PluginHost::configGet(const QString& pluginId, const QString& key, const QJsonValue& fallback) const
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        return fallback;
    }
    const Plugin& plugin = *m_plugins[idx];
    const auto it = plugin.config.constFind(key);
    if (it == plugin.config.constEnd()) {
        return fallback;
    }
    return it.value();
}

bool PluginHost::configSet(const QString& pluginId, const QString& key, const QJsonValue& value)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        return false;
    }
    Plugin& plugin = *m_plugins[idx];
    plugin.config.insert(key, value);
    return savePluginConfig(plugin);
}

bool PluginHost::savePluginConfig(const Plugin& plugin) const
{
    const QString path = pluginConfigPath(plugin.id);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << "PluginHost: cannot write config" << path << ":" << file.errorString();
        return false;
    }
    file.write(QJsonDocument(plugin.config).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        qWarning().noquote() << "PluginHost: cannot commit config" << path << ":" << file.errorString();
        return false;
    }
    return true;
}

bool PluginHost::saveEnabledState() const
{
    QJsonObject enabledObj;
    for (const auto& ptr : m_plugins) {
        enabledObj.insert(ptr->id, ptr->enabled);
    }
    QJsonObject root;
    root.insert(QStringLiteral("enabled"), enabledObj);

    const QString path = m_configDir + QStringLiteral("/state.json");
    QDir().mkpath(m_configDir);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning().noquote() << "PluginHost: cannot write state file" << path;
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
}

bool PluginHost::setShortcutRules(const QString& pluginId, const QJsonObject& spec, QString* error)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        if (error) *error = QStringLiteral("unknown plugin");
        return false;
    }
    Plugin& plugin = *m_plugins[idx];

    ShortcutRuleSet rules;
    QString parseError;
    if (!buildShortcutRuleSet(spec, &rules, &parseError)) {
        if (error) *error = parseError;
        return false;
    }

    if (plugin.state != QLatin1String("running") || !plugin.runtime) {
        if (error) *error = QStringLiteral("plugin is not running");
        return false;
    }

    plugin.rules = rules;
    plugin.hasRules = true;
    qInfo().noquote() << "PluginHost:" << plugin.id << "installed shortcut rule table:"
                      << (rules.defaultAction == ShortcutAction::Remote ? "default=remote" : "default=local")
                      << "rules=" << rules.rules.size();
    rebuildShortcutTable();
    return true;
}

bool PluginHost::setUiPanel(const QString& pluginId, const QJsonObject& schema, QString* error)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        if (error) *error = QStringLiteral("unknown plugin");
        return false;
    }
    Plugin& plugin = *m_plugins[idx];

    if (!schema.value(QStringLiteral("items")).isArray()) {
        if (error) *error = QStringLiteral("panel.items must be an array");
        return false;
    }

    QJsonObject normalized;
    QString panelId = schema.value(QStringLiteral("id")).toString(plugin.id);
    if (panelId.isEmpty()) panelId = plugin.id;
    normalized.insert(QStringLiteral("id"), panelId);
    normalized.insert(QStringLiteral("title"), schema.value(QStringLiteral("title")).toString(plugin.name));
    if (schema.contains(QStringLiteral("description"))) {
        normalized.insert(QStringLiteral("description"), schema.value(QStringLiteral("description")));
    }

    QJsonArray outItems;
    QSet<QString> seenIds;
    const QJsonArray items = schema.value(QStringLiteral("items")).toArray();
    for (int i = 0; i < items.size(); ++i) {
        if (!items.at(i).isObject()) {
            if (error) *error = QStringLiteral("panel.items[%1] must be an object").arg(i);
            return false;
        }
        const QJsonObject item = items.at(i).toObject();
        const QString id = item.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            if (error) *error = QStringLiteral("panel.items[%1] is missing an id").arg(i);
            return false;
        }
        if (seenIds.contains(id)) {
            if (error) *error = QStringLiteral("duplicate panel item id '%1'").arg(id);
            return false;
        }
        seenIds.insert(id);

        const QString type = item.value(QStringLiteral("type")).toString();
        if (!isSupportedUiType(type)) {
            if (error) *error = QStringLiteral("panel item '%1' has unsupported type '%2'").arg(id, type);
            return false;
        }

        QJsonObject out;
        out.insert(QStringLiteral("id"), id);
        out.insert(QStringLiteral("type"), type);
        out.insert(QStringLiteral("label"), item.value(QStringLiteral("label")).toString(id));
        if (item.contains(QStringLiteral("description"))) {
            out.insert(QStringLiteral("description"), item.value(QStringLiteral("description")).toString());
        }
        if (item.contains(QStringLiteral("hud"))) {
            out.insert(QStringLiteral("hud"), item.value(QStringLiteral("hud")).toBool());
        }
        if (item.contains(QStringLiteral("tray"))) {
            out.insert(QStringLiteral("tray"), item.value(QStringLiteral("tray")).toBool());
        }
        if (item.contains(QStringLiteral("placeholder"))) {
            out.insert(QStringLiteral("placeholder"), item.value(QStringLiteral("placeholder")).toString());
        }

        if (type == QLatin1String("status")) {
            const QJsonValue value = item.value(QStringLiteral("value"));
            out.insert(QStringLiteral("value"), value.isUndefined() ? QJsonValue(QString()) : value);
        }
        else if (type == QLatin1String("toggle")) {
            out.insert(QStringLiteral("value"), item.value(QStringLiteral("value")).toBool(false));
        }
        else if (type == QLatin1String("select")) {
            const QJsonArray rawOptions = item.value(QStringLiteral("options")).toArray();
            if (rawOptions.isEmpty()) {
                if (error) *error = QStringLiteral("select item '%1' needs options").arg(id);
                return false;
            }
            QJsonArray options;
            for (const QJsonValue& rawOption : rawOptions) {
                QJsonObject option;
                if (rawOption.isObject()) {
                    const QJsonObject o = rawOption.toObject();
                    if (!o.contains(QStringLiteral("value"))) {
                        if (error) *error = QStringLiteral("select item '%1' option is missing value").arg(id);
                        return false;
                    }
                    option = o;
                    if (!option.contains(QStringLiteral("label"))) {
                        option.insert(QStringLiteral("label"), scalarToString(o.value(QStringLiteral("value"))));
                    }
                }
                else {
                    option.insert(QStringLiteral("value"), rawOption);
                    option.insert(QStringLiteral("label"), scalarToString(rawOption));
                }
                options.append(option);
            }
            out.insert(QStringLiteral("options"), options);
            QJsonValue value = item.value(QStringLiteral("value"));
            if (value.isUndefined()) {
                value = options.at(0).toObject().value(QStringLiteral("value"));
            }
            out.insert(QStringLiteral("value"), value);
        }
        else if (type == QLatin1String("number") || type == QLatin1String("slider")) {
            out.insert(QStringLiteral("value"), item.value(QStringLiteral("value")).toDouble(0));
            out.insert(QStringLiteral("min"), item.value(QStringLiteral("min")).toDouble(0));
            out.insert(QStringLiteral("max"), item.value(QStringLiteral("max")).toDouble(100));
            out.insert(QStringLiteral("step"), item.value(QStringLiteral("step")).toDouble(1));
        }
        else if (type == QLatin1String("text") || type == QLatin1String("keybind")) {
            out.insert(QStringLiteral("value"), item.value(QStringLiteral("value")).toString());
        }
        else if (type == QLatin1String("list")) {
            QJsonValue value = item.value(QStringLiteral("value"));
            if (!value.isArray()) {
                value = QJsonArray();
            }
            out.insert(QStringLiteral("value"), value);
        }
        else if (type == QLatin1String("button")) {
            out.insert(QStringLiteral("danger"), item.value(QStringLiteral("danger")).toBool(false));
        }

        outItems.append(out);
    }
    normalized.insert(QStringLiteral("items"), outItems);

    plugin.panelSchema = normalized;
    emit pluginsChanged();
    return true;
}

bool PluginHost::setPanelValue(const QString& pluginId, const QString& panelId, const QString& itemId,
                               const QJsonValue& value, QString* error)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        if (error) *error = QStringLiteral("unknown plugin");
        return false;
    }
    Plugin& plugin = *m_plugins[idx];
    if (!plugin.panelSchema.contains(QStringLiteral("items"))) {
        if (error) *error = QStringLiteral("plugin has no panel");
        return false;
    }
    if (!panelId.isEmpty() && plugin.panelSchema.value(QStringLiteral("id")).toString() != panelId) {
        if (error) *error = QStringLiteral("unknown panel '%1'").arg(panelId);
        return false;
    }

    QJsonArray items = plugin.panelSchema.value(QStringLiteral("items")).toArray();
    for (int i = 0; i < items.size(); ++i) {
        QJsonObject item = items.at(i).toObject();
        if (item.value(QStringLiteral("id")).toString() == itemId) {
            // Lua cannot distinguish an empty table from an empty array. For
            // list controls an empty object therefore means "empty list".
            QJsonValue normalizedValue = value;
            if (item.value(QStringLiteral("type")).toString() == QLatin1String("list") &&
                value.isObject() && value.toObject().isEmpty()) {
                normalizedValue = QJsonArray();
            }
            item.insert(QStringLiteral("value"), normalizedValue);
            items.replace(i, item);
            plugin.panelSchema.insert(QStringLiteral("items"), items);
            emit pluginsChanged();
            return true;
        }
    }

    if (error) *error = QStringLiteral("unknown panel item '%1'").arg(itemId);
    return false;
}

void PluginHost::setUiValue(const QString& pluginId, const QString& itemId, const QVariant& value)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        return;
    }
    Plugin& plugin = *m_plugins[idx];
    const QString panelId = plugin.panelSchema.value(QStringLiteral("id")).toString();
    const QJsonValue jsonValue = QJsonValue::fromVariant(value);

    QString error;
    if (!setPanelValue(pluginId, panelId, itemId, jsonValue, &error)) {
        qWarning().noquote() << "PluginHost: setUiValue failed:" << error;
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("panel"), panelId);
    payload.insert(QStringLiteral("item"), itemId);
    payload.insert(QStringLiteral("value"), jsonValue);
    dispatchToPlugin(idx, QStringLiteral("ui_changed"), payload);
}

void PluginHost::triggerAction(const QString& pluginId, const QString& itemId)
{
    const int idx = findPlugin(pluginId);
    if (idx < 0) {
        return;
    }
    const QJsonObject panel = m_plugins[idx]->panelSchema;
    const QString panelId = panel.value(QStringLiteral("id")).toString();

    QJsonObject payload;
    payload.insert(QStringLiteral("panel"), panelId);
    payload.insert(QStringLiteral("item"), itemId);
    dispatchToPlugin(idx, QStringLiteral("ui_action"), payload);
}

bool PluginHost::isValidShortcut(const QString& combo) const
{
    return parseShortcut(combo, nullptr, nullptr);
}

void PluginHost::logFromPlugin(const QString& pluginId, const QString& level, const QString& message)
{
    const QString line = QStringLiteral("[plugin:%1] %2").arg(pluginId, message);
    if (level == QLatin1String("error")) {
        qCritical().noquote() << line;
    }
    else if (level == QLatin1String("warn")) {
        qWarning().noquote() << line;
    }
    else if (level == QLatin1String("debug")) {
        qDebug().noquote() << line;
    }
    else {
        qInfo().noquote() << line;
    }
}

void PluginHost::notifyFromPlugin(const QString& pluginId, const QString& level, const QString& text)
{
    qInfo().noquote() << QStringLiteral("[plugin:%1] notify(%2): %3").arg(pluginId, level, text);
    emit notification(pluginId, level, text);
}

void PluginHost::releaseModifiers()
{
#ifdef Q_OS_WIN
    InputHookWin::instance().releaseModifiers();
#endif
}

void PluginHost::refreshHud()
{
    QStringList lines;
    for (const auto& ptr : m_plugins) {
        const Plugin& plugin = *ptr;
        if (plugin.state != QLatin1String("running")) continue;
        const QJsonArray items = plugin.panelSchema.value(QStringLiteral("items")).toArray();
        for (const QJsonValue& value : items) {
            const QJsonObject item = value.toObject();
            if (!item.value(QStringLiteral("hud")).toBool()) continue;
            const QString label = item.value(QStringLiteral("label")).toString();
            const QString text = scalarToString(item.value(QStringLiteral("value")));
            if (text.isEmpty()) {
                lines << label;
            }
            else {
                lines << QStringLiteral("%1: %2").arg(label, text);
            }
        }
    }
    const QString hud = lines.join(QLatin1Char('\n'));
    if (hud != m_lastHudText) {
        m_lastHudText = hud;
        qInfo().noquote() << "PluginHost: HUD text changed (" << hud.size() << " chars)";
        emit hudChanged(hud);
    }
}

bool PluginHost::requestMouseMode(bool absolute)
{
    if (!m_mouseModeCallback) {
        return false;
    }
    return m_mouseModeCallback(absolute);
}

void PluginHost::rebuildShortcutTable()
{
    ShortcutRuleSet combined;
    combined.active = false;
    bool first = true;

    for (const auto& ptr : m_plugins) {
        const Plugin& plugin = *ptr;
        if (!plugin.hasRules || plugin.state != QLatin1String("running") || !plugin.runtime) {
            continue;
        }
        if (first) {
            combined.defaultAction = plugin.rules.defaultAction;
            first = false;
        }
        for (auto it = plugin.rules.rules.constBegin(); it != plugin.rules.rules.constEnd(); ++it) {
            combined.rules.insert(it.key(), it.value());
        }
        combined.active = true;
    }

    const bool wasActive = m_shortcutRules.active;
    m_shortcutRules = combined;

#ifdef Q_OS_WIN
    InputHookWin::instance().setRuleSet(m_shortcutRules);
#endif

    if (wasActive != combined.active) {
        emit shortcutFilterActiveChanged();
    }
}
