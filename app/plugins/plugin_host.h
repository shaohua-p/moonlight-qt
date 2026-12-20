// Moonlight Plugin Host - native plugin base (Phase 1)
//
// Owns plugin discovery/lifecycle, the Lua runtime for each plugin, the
// per-plugin JSON config, the declarative UI schema, the event bus and the
// shortcut filter rule table.
//
// QML sees this object as the "PluginHost" singleton.

#pragma once

#include "shortcut_rule.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QStringList>
#include <QVariantList>

#include <functional>
#include <memory>
#include <vector>

class LuaRuntime;

class PluginHost : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList plugins READ plugins NOTIFY pluginsChanged)
    Q_PROPERTY(bool shortcutFilterActive READ isShortcutFilterActive NOTIFY shortcutFilterActiveChanged)
    Q_PROPERTY(QString pluginDirectory READ pluginDirectory CONSTANT)

public:
    static PluginHost& instance();

    // Discover plugins under the plugin directory and start enabled ones.
    // Must be called once, on the GUI thread, after QCoreApplication exists
    // and before the QML engine loads main.qml.
    void initialize();
    void shutdown();

    QVariantList plugins() const;
    QString pluginDirectory() const { return m_pluginDirectory; }
    bool isShortcutFilterActive() const { return m_shortcutRules.active; }
    const MoonlightShortcut::ShortcutRuleSet& shortcutRules() const { return m_shortcutRules; }
    // Compact text for the in-stream HUD, built from panel items marked hud=true.
    QString hudText() const { return m_lastHudText; }

    // ---- QML API ---------------------------------------------------------
    Q_INVOKABLE void setPluginEnabled(const QString& id, bool enabled);
    Q_INVOKABLE void setUiValue(const QString& pluginId, const QString& itemId, const QVariant& value);
    Q_INVOKABLE void triggerAction(const QString& pluginId, const QString& itemId);
    Q_INVOKABLE bool isValidShortcut(const QString& combo) const;

    // ---- Lua API backend -------------------------------------------------
    void logFromPlugin(const QString& pluginId, const QString& level, const QString& message);
    QJsonValue configGet(const QString& pluginId, const QString& key, const QJsonValue& fallback) const;
    bool configSet(const QString& pluginId, const QString& key, const QJsonValue& value);
    bool setShortcutRules(const QString& pluginId, const QJsonObject& spec, QString* error);
    bool setUiPanel(const QString& pluginId, const QJsonObject& schema, QString* error);
    bool setPanelValue(const QString& pluginId, const QString& panelId, const QString& itemId,
                       const QJsonValue& value, QString* error);
    void notifyFromPlugin(const QString& pluginId, const QString& level, const QString& text);
    void releaseModifiers();
    bool requestMouseMode(bool absolute);
    void setMouseModeCallback(std::function<bool(bool)> callback) { m_mouseModeCallback = std::move(callback); }
    void clearMouseModeCallback() { m_mouseModeCallback = nullptr; }

    // Broadcast an event to every running plugin that registered a handler.
    // Returns the number of plugins whose handler ran successfully.
    int dispatchEvent(const QString& event, const QJsonValue& payload = QJsonValue(QJsonValue::Null));

signals:
    void pluginsChanged();
    void shortcutFilterActiveChanged();
    void notification(const QString& pluginId, const QString& level, const QString& text);
    void hudChanged(const QString& text);

private:
    struct Plugin {
        QString id;
        QString name;
        QString version;
        QString description;
        QString directory;
        QString entryPath;
        QStringList capabilities;
        bool defaultEnabled = true;
        bool enabled = false;
        bool requiresHostAgent = false;
        QString state = QStringLiteral("disabled"); // disabled | running | error
        QString error;
        QJsonObject config;
        QJsonObject panelSchema; // normalized; empty when the plugin has no panel
        bool hasRules = false;
        MoonlightShortcut::ShortcutRuleSet rules;
        std::unique_ptr<LuaRuntime> runtime;
    };

    PluginHost() = default;
    ~PluginHost() override;
    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    void discoverPlugins();
    bool readManifest(const QString& directory, Plugin* out);
    void loadRuntime(Plugin& plugin);
    void unloadRuntime(Plugin& plugin);
    void faultPlugin(int index, const QString& error);
    void rebuildShortcutTable();
    void refreshHud();
    void dispatchToPlugin(int index, const QString& event, const QJsonValue& payload);

    int findPlugin(const QString& id) const;
    QString configDirectory() const;
    QString pluginConfigPath(const QString& id) const;
    bool savePluginConfig(const Plugin& plugin) const;
    bool saveEnabledState() const;

    std::vector<std::unique_ptr<Plugin>> m_plugins;
    MoonlightShortcut::ShortcutRuleSet m_shortcutRules;
    QString m_pluginDirectory;
    QString m_configDir;
    bool m_initialized = false;
    std::function<bool(bool)> m_mouseModeCallback;
    QString m_lastHudText;
};
