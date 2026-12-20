// Unit / integration tests for the Phase 1 plugin host, Lua sandbox and
// shortcut filter rule engine. Run with QtTest (see README in this folder).

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "plugins/lua_runtime.h"
#include "plugins/host_bridge.h"
#include "plugins/plugin_host.h"
#include "plugins/shortcut_rule.h"

using namespace MoonlightShortcut;

class PluginTests : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_configDir;
    QTemporaryDir m_scriptDir;

    QString writeScript(const QString& name, const QByteArray& source)
    {
        const QString path = m_scriptDir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            qFatal("cannot write test script %s", qPrintable(path));
        }
        file.write(source);
        file.close();
        return path;
    }

    static QVariantMap pluginInfo(const QString& id = QStringLiteral("shortcut-filter"))
    {
        const QVariantList plugins = PluginHost::instance().plugins();
        for (const QVariant& p : plugins) {
            const QVariantMap map = p.toMap();
            if (map.value(QStringLiteral("id")).toString() == id) {
                return map;
            }
        }
        return QVariantMap();
    }

    static QVariantMap panelItem(const QString& itemId)
    {
        const QVariantMap info = pluginInfo();
        const QVariantMap panel = info.value(QStringLiteral("panel")).toMap();
        const QVariantList items = panel.value(QStringLiteral("items")).toList();
        for (const QVariant& item : items) {
            const QVariantMap map = item.toMap();
            if (map.value(QStringLiteral("id")).toString() == itemId) {
                return map;
            }
        }
        return QVariantMap();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_configDir.isValid());
        QVERIFY(m_scriptDir.isValid());

        // Keep the test isolated from a real Moonlight configuration.
        qputenv("MOONLIGHT_PLUGIN_DIR", QByteArray(MOONLIGHT_TEST_REPO_ROOT "/plugins"));
        qputenv("MOONLIGHT_PLUGIN_CONFIG_DIR", m_configDir.path().toUtf8());

        PluginHost::instance().initialize();
        QVERIFY2(PluginHost::instance().isShortcutFilterActive(),
                 "shortcut-filter plugin should load and install its rule table");
    }

    void cleanupTestCase()
    {
        PluginHost::instance().shutdown();
    }

    // ------------------------------------------------------------------
    // Pure shortcut rule model
    // ------------------------------------------------------------------
    void shortcutParsing()
    {
        ShortcutCombo c;
        QString err;

        QVERIFY2(parseShortcut(QStringLiteral("Alt+Tab"), &c, &err), qPrintable(err));
        QCOMPARE(int(c.mods), int(ModAlt));
        QCOMPARE(int(c.vk), 0x09);

        QVERIFY(parseShortcut(QStringLiteral(" ctrl + shift + esc "), &c, &err));
        QCOMPARE(int(c.mods), int(ModCtrl | ModShift));
        QCOMPARE(int(c.vk), 0x1B);

        QVERIFY(parseShortcut(QStringLiteral("win+g"), &c, &err));
        QCOMPARE(int(c.mods), int(ModWin));
        QCOMPARE(int(c.vk), int('G'));

        QVERIFY(parseShortcut(QStringLiteral("F12"), &c, &err));
        QCOMPARE(int(c.mods), 0);
        QCOMPARE(int(c.vk), 0x7B);

        QVERIFY(parseShortcut(QStringLiteral("Ctrl+Alt+Delete"), &c, &err));
        QCOMPARE(int(c.mods), int(ModCtrl | ModAlt));
        QCOMPARE(int(c.vk), 0x2E);

        QVERIFY(parseShortcut(QStringLiteral("Win+Shift+S"), &c, &err));
        QCOMPARE(int(c.mods), int(ModWin | ModShift));
        QCOMPARE(int(c.vk), int('S'));

        QVERIFY(parseShortcut(QStringLiteral("Alt+Ctrl+Tab"), &c, &err));
        QCOMPARE(int(c.mods), int(ModCtrl | ModAlt));

        QVERIFY(parseShortcut(QStringLiteral("Num5"), &c, &err));
        QCOMPARE(int(c.vk), 0x65);

        QCOMPARE(formatShortcut(ModCtrl | ModAlt, 0x09), QStringLiteral("Ctrl+Alt+Tab"));
        QCOMPARE(formatShortcut(ModWin, 'G'), QStringLiteral("Win+G"));
        QCOMPARE(formatShortcut(ModAlt, 0x09), QStringLiteral("Alt+Tab"));

        QVERIFY(!parseShortcut(QString(), &c, &err));
        QVERIFY(!err.isEmpty());
        QVERIFY(!parseShortcut(QStringLiteral("Alt"), &c, &err));         // modifier only
        QVERIFY(!parseShortcut(QStringLiteral("Ctrl+Nope"), &c, &err));   // unknown key
        QVERIFY(!parseShortcut(QStringLiteral("Ctrl+Ctrl+Tab"), &c, &err)); // duplicate modifier
        QVERIFY(!parseShortcut(QStringLiteral("Ctrl+Tab+X"), &c, &err));  // two keys
    }

    void shortcutRuleSet()
    {
        QJsonArray rules;
        rules.append(QJsonObject{{QStringLiteral("combo"), QStringLiteral("Alt+Tab")},
                                 {QStringLiteral("action"), QStringLiteral("local")}});
        rules.append(QJsonObject{{QStringLiteral("combo"), QStringLiteral("Win+D")},
                                 {QStringLiteral("action"), QStringLiteral("remote")}});
        rules.append(QJsonObject{{QStringLiteral("combo"), QStringLiteral("Ctrl+K")},
                                 {QStringLiteral("action"), QStringLiteral("consume")}});

        QJsonObject spec;
        spec.insert(QStringLiteral("default_action"), QStringLiteral("remote"));
        spec.insert(QStringLiteral("rules"), rules);

        ShortcutRuleSet set;
        QString err;
        QVERIFY2(buildShortcutRuleSet(spec, &set, &err), qPrintable(err));
        QVERIFY(set.active);
        QVERIFY(set.defaultAction == ShortcutAction::Remote);
        QCOMPARE(set.rules.size(), 3);
        QVERIFY(actionForCombo(set, ModAlt, 0x09) == ShortcutAction::Local);
        QVERIFY(actionForCombo(set, ModWin, 'D') == ShortcutAction::Remote);
        QVERIFY(actionForCombo(set, ModCtrl, 'K') == ShortcutAction::Consume);
        QVERIFY(actionForCombo(set, 0, 'A') == ShortcutAction::Remote);

        // An empty spec is valid and uses local as the safe default.
        ShortcutRuleSet emptySet;
        QVERIFY(buildShortcutRuleSet(QJsonObject(), &emptySet, &err));
        QVERIFY(emptySet.active);
        QVERIFY(emptySet.defaultAction == ShortcutAction::Local);
        QVERIFY(emptySet.rules.isEmpty());

        auto expectInvalid = [](const QJsonObject& bad) {
            ShortcutRuleSet out;
            QString error;
            return !buildShortcutRuleSet(bad, &out, &error) && !error.isEmpty();
        };

        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("default_action"), QStringLiteral("consume")}}));
        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("default_action"), QStringLiteral("nope")}}));
        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("rules"), QStringLiteral("not-an-array")}}));
        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("rules"), QJsonArray{
            QJsonObject{{QStringLiteral("combo"), QStringLiteral("Alt+Tab")}}}}})); // missing action
        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("rules"), QJsonArray{
            QJsonObject{{QStringLiteral("combo"), QStringLiteral("Alt+Bogus")},
                        {QStringLiteral("action"), QStringLiteral("local")}}}}}));
        QVERIFY(expectInvalid(QJsonObject{{QStringLiteral("rules"), QJsonArray{
            QJsonObject{{QStringLiteral("combo"), QStringLiteral("Alt+Tab")},
                        {QStringLiteral("action"), QStringLiteral("maybe")}}}}}));
    }

    void shortcutModifierPolicy()
    {
        ShortcutRuleSet allow;
        allow.active = true;
        allow.defaultAction = ShortcutAction::Remote;
        allow.rules.insert(shortcutKey(ModAlt, 0x09), ShortcutAction::Local);

        // A local Alt+Tab needs Alt to reach the OS, but Ctrl/Win stay captured.
        QVERIFY(shouldPassModifier(allow, ModAlt));
        QVERIFY(!shouldPassModifier(allow, ModCtrl));
        QVERIFY(!shouldPassModifier(allow, ModShift));
        QVERIFY(!shouldPassModifier(allow, ModWin));

        // Plain modifiers are all captured when no local rule uses them.
        ShortcutRuleSet allowEmpty;
        allowEmpty.active = true;
        allowEmpty.defaultAction = ShortcutAction::Remote;
        QVERIFY(!shouldPassModifier(allowEmpty, ModAlt));
        QVERIFY(!shouldPassModifier(allowEmpty, ModCtrl));
        QVERIFY(!shouldPassModifier(allowEmpty, ModWin));

        // Blocklist mode defaults to local: the OS must see all modifiers.
        ShortcutRuleSet block;
        block.active = true;
        block.defaultAction = ShortcutAction::Local;
        block.rules.insert(shortcutKey(ModWin, 'D'), ShortcutAction::Remote);
        QVERIFY(shouldPassModifier(block, ModWin));
        QVERIFY(shouldPassModifier(block, ModAlt));
        QVERIFY(actionForCombo(block, ModWin, 'D') == ShortcutAction::Remote);
        QVERIFY(actionForCombo(block, ModWin, 'E') == ShortcutAction::Local);

        ShortcutRuleSet inactive;
        QVERIFY(shouldPassModifier(inactive, ModAlt));
    }

    void deferredWinPolicy()
    {
        // A local Win rule under a default-remote allowlist creates both
        // possible outcomes for the Win modifier -> must defer.
        ShortcutRuleSet allowMixed;
        allowMixed.active = true;
        allowMixed.defaultAction = ShortcutAction::Remote;
        allowMixed.rules.insert(shortcutKey(ModWin, 'G'), ShortcutAction::Local);
        QVERIFY(needsDeferredWinHandling(allowMixed));

        // A remote Win rule in a default-local blocklist must not leak a bare
        // Win press to the OS (which would open the local Start menu).
        ShortcutRuleSet blockMixed;
        blockMixed.active = true;
        blockMixed.defaultAction = ShortcutAction::Local;
        blockMixed.rules.insert(shortcutKey(ModWin, 'R'), ShortcutAction::Remote);
        QVERIFY(needsDeferredWinHandling(blockMixed));

        // Pure remote Win handling: no local Win combos -> normal swallow path.
        ShortcutRuleSet allowPure;
        allowPure.active = true;
        allowPure.defaultAction = ShortcutAction::Remote;
        QVERIFY(!needsDeferredWinHandling(allowPure));

        // Pure local Win handling: pass Win straight through.
        ShortcutRuleSet blockPure;
        blockPure.active = true;
        blockPure.defaultAction = ShortcutAction::Local;
        blockPure.rules.insert(shortcutKey(ModWin, 'E'), ShortcutAction::Local);
        QVERIFY(!needsDeferredWinHandling(blockPure));

        // A non-Win rule must not switch on Win deferral.
        ShortcutRuleSet ctrlOnly;
        ctrlOnly.active = true;
        ctrlOnly.defaultAction = ShortcutAction::Local;
        ctrlOnly.rules.insert(shortcutKey(ModCtrl, 'K'), ShortcutAction::Remote);
        QVERIFY(!needsDeferredWinHandling(ctrlOnly));

        ShortcutRuleSet inactive;
        QVERIFY(!needsDeferredWinHandling(inactive));
    }

    // ------------------------------------------------------------------
    // Lua sandbox, timeout and host bridge
    // ------------------------------------------------------------------
    void sandboxAndTimeouts()
    {
        {
            const QString path = writeScript(QStringLiteral("sandbox.lua"), R"LUA(
assert(type(moonlight) == "table")
assert(type(moonlight.on) == "function")
assert(type(moonlight.input.set_shortcut_rules) == "function")
assert(type(moonlight.input.is_valid_shortcut) == "function")
assert(os == nil and io == nil and package == nil and debug == nil)
assert(dofile == nil and loadfile == nil and load == nil and require == nil)
assert(type(print) == "function")
assert(type(moonlight.config.get) == "function")
assert(moonlight.input.is_valid_shortcut("Alt+Tab") == true)
assert(moonlight.input.is_valid_shortcut("Alt+Nope") == false)
moonlight.log.info("sandbox ok")
)LUA");
            LuaRuntime runtime(&PluginHost::instance(), QStringLiteral("unit-test"));
            QString error;
            QVERIFY2(runtime.loadFile(path, &error), qPrintable(error));
        }

        {
            const QString path = writeScript(QStringLiteral("error.lua"), "error('init boom')\n");
            LuaRuntime runtime(&PluginHost::instance(), QStringLiteral("unit-test"));
            QString error;
            QVERIFY(!runtime.loadFile(path, &error));
            QVERIFY2(error.contains(QStringLiteral("init boom")), qPrintable(error));
        }

        {
            const QString path = writeScript(QStringLiteral("timeout.lua"), "while true do end\n");
            LuaRuntime runtime(&PluginHost::instance(), QStringLiteral("unit-test"));
            QString error;
            QElapsedTimer timer;
            timer.start();
            QVERIFY(!runtime.loadFile(path, &error));
            QVERIFY2(error.contains(QStringLiteral("timed out")), qPrintable(error));
            QVERIFY2(timer.elapsed() < 5000, "init timeout took too long");
        }

        {
            const QString path = writeScript(QStringLiteral("handler.lua"), R"LUA(
moonlight.on("spin", function(ev) while true do end end)
moonlight.on("bad", function(ev) error("handler boom") end)
moonlight.on("ok", function(ev) moonlight.config.set("unit_ok", ev.value) end)
)LUA");
            LuaRuntime runtime(&PluginHost::instance(), QStringLiteral("shortcut-filter"));
            QString error;
            QVERIFY2(runtime.loadFile(path, &error), qPrintable(error));

            QElapsedTimer timer;
            timer.start();
            QVERIFY(!runtime.dispatch(QStringLiteral("spin"), QJsonValue(), &error));
            QVERIFY2(error.contains(QStringLiteral("timed out")), qPrintable(error));
            QVERIFY2(timer.elapsed() < 1500, "handler timeout took too long");

            QVERIFY(!runtime.dispatch(QStringLiteral("bad"), QJsonValue(), &error));
            QVERIFY2(error.contains(QStringLiteral("handler boom")), qPrintable(error));

            QVERIFY(runtime.dispatch(QStringLiteral("ok"), QJsonObject{{QStringLiteral("value"), 7}}, &error));
            QCOMPARE(PluginHost::instance()
                         .configGet(QStringLiteral("shortcut-filter"), QStringLiteral("unit_ok"), QJsonValue())
                         .toInt(),
                     7);
        }
    }

    void luaHostBridge()
    {
        const QString path = writeScript(QStringLiteral("bridge.lua"), R"LUA(
local missing = moonlight.config.get("unit_missing", "fallback")
assert(missing == "fallback")

moonlight.on("ping", function(ev)
    moonlight.config.set("unit_pong", ev.value + 1)
    moonlight.config.set("unit_payload", ev)
    moonlight.log.info("ping handled")
end)

moonlight.on("cfgcheck", function(ev)
    assert(moonlight.config.get("unit_pong", -1) == 42)
end)
)LUA");

        LuaRuntime runtime(&PluginHost::instance(), QStringLiteral("shortcut-filter"));
        QString error;
        QVERIFY2(runtime.loadFile(path, &error), qPrintable(error));

        QJsonArray list{1, 2, 3};
        QJsonObject payload{{QStringLiteral("value"), 41},
                            {QStringLiteral("text"), QString::fromUtf8("héllo")},
                            {QStringLiteral("list"), list}};
        QVERIFY2(runtime.dispatch(QStringLiteral("ping"), payload, &error), qPrintable(error));

        QCOMPARE(PluginHost::instance()
                     .configGet(QStringLiteral("shortcut-filter"), QStringLiteral("unit_pong"), QJsonValue())
                     .toInt(),
                 42);
        const QJsonObject got = PluginHost::instance()
                                    .configGet(QStringLiteral("shortcut-filter"), QStringLiteral("unit_payload"), QJsonValue())
                                    .toObject();
        QCOMPARE(got.value(QStringLiteral("text")).toString(), QString::fromUtf8("héllo"));
        QCOMPARE(got.value(QStringLiteral("list")).toArray().size(), 3);
        QCOMPARE(got.value(QStringLiteral("list")).toArray().at(2).toInt(), 3);

        QVERIFY(runtime.dispatch(QStringLiteral("cfgcheck"), QJsonValue(), &error));

        // Dispatching an event with no handler is a no-op success.
        QVERIFY(runtime.dispatch(QStringLiteral("nobody-listens"), QJsonValue(), &error));
    }

    // ------------------------------------------------------------------
    // End-to-end plugin host + real shortcut-filter plugin
    // ------------------------------------------------------------------
    void pluginHostShortcutFilter()
    {
        PluginHost& host = PluginHost::instance();

        const QVariantMap info = pluginInfo();
        QVERIFY(!info.isEmpty());
        QCOMPARE(info.value(QStringLiteral("name")).toString(), QString::fromUtf8("系统快捷键过滤"));
        QCOMPARE(info.value(QStringLiteral("version")).toString(), QStringLiteral("0.1.0"));
        QVERIFY(info.value(QStringLiteral("enabled")).toBool());
        QCOMPARE(info.value(QStringLiteral("state")).toString(), QStringLiteral("running"));
        QVERIFY(info.value(QStringLiteral("error")).toString().isEmpty());

        const QVariantMap panel = info.value(QStringLiteral("panel")).toMap();
        QCOMPARE(panel.value(QStringLiteral("id")).toString(), QStringLiteral("shortcut-filter"));
        const QVariantList items = panel.value(QStringLiteral("items")).toList();
        QVERIFY(items.size() >= 5);
        QCOMPARE(panelItem(QStringLiteral("mode")).value(QStringLiteral("type")).toString(),
                 QStringLiteral("select"));
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("type")).toString(),
                 QStringLiteral("list"));
        QCOMPARE(panelItem(QStringLiteral("mode")).value(QStringLiteral("value")).toString(),
                 QStringLiteral("allowlist"));

        // Default plugin state: allowlist mode with no rules = capture all
        // system shortcuts for the remote host, but through our hook.
        QVERIFY(host.isShortcutFilterActive());
        QVERIFY(host.shortcutRules().defaultAction == ShortcutAction::Remote);
        QVERIFY(host.shortcutRules().rules.isEmpty());

        // Add Alt+Tab via the keybind UI path.
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("add_combo"), QStringLiteral("Alt+Tab"));
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 1);
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().first().toString(),
                 QStringLiteral("Alt+Tab"));
        QVERIFY(panelItem(QStringLiteral("add_combo")).value(QStringLiteral("value")).toString().isEmpty());
        QVERIFY(host.shortcutRules().rules.contains(shortcutKey(ModAlt, 0x09)));
        QVERIFY(host.shortcutRules().rules.value(shortcutKey(ModAlt, 0x09)) == ShortcutAction::Local);
        QVERIFY(host.shortcutRules().defaultAction == ShortcutAction::Remote);
        QVERIFY(shouldPassModifier(host.shortcutRules(), ModAlt));
        QVERIFY(!shouldPassModifier(host.shortcutRules(), ModCtrl));
        QVERIFY(panelItem(QStringLiteral("status")).value(QStringLiteral("value")).toString().contains(
            QString::fromUtf8("1 条规则")));

        // Add another rule and check ordering-independent semantics.
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("add_combo"), QStringLiteral("Win+G"));
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 2);
        QVERIFY(shouldPassModifier(host.shortcutRules(), ModWin));
        QVERIFY(host.shortcutRules().rules.value(shortcutKey(ModWin, 'G')) == ShortcutAction::Local);

        // Invalid and duplicate input must not change the rule table.
        QSignalSpy spy(&host, &PluginHost::notification);
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("add_combo"), QStringLiteral("Ctrl+NotAKey"));
        QVERIFY(spy.count() >= 1);
        QCOMPARE(spy.last().at(1).toString(), QStringLiteral("warn"));
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 2);

        const int before = spy.count();
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("add_combo"), QStringLiteral("Alt+Tab"));
        QVERIFY(spy.count() > before);
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 2);

        // Switch to blocklist mode: all listed rules now capture for remote.
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("mode"), QStringLiteral("blocklist"));
        QVERIFY(host.shortcutRules().defaultAction == ShortcutAction::Local);
        QVERIFY(host.shortcutRules().rules.value(shortcutKey(ModAlt, 0x09)) == ShortcutAction::Remote);
        QVERIFY(host.shortcutRules().rules.value(shortcutKey(ModWin, 'G')) == ShortcutAction::Remote);
        QVERIFY(shouldPassModifier(host.shortcutRules(), ModWin));
        QCOMPARE(panelItem(QStringLiteral("mode")).value(QStringLiteral("value")).toString(),
                 QStringLiteral("blocklist"));

        // Direct list edit goes through sanitize_list (invalid entries dropped).
        QStringList newRules;
        newRules << QStringLiteral("Ctrl+Shift+Esc") << QStringLiteral("NotACombo") << QStringLiteral("Alt+Tab")
                 << QStringLiteral("Alt+Tab");
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("rules"), newRules);
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 2);
        QVERIFY(host.shortcutRules().rules.value(shortcutKey(ModCtrl | ModShift, 0x1B)) == ShortcutAction::Remote);

        // Reset button restores defaults.
        host.triggerAction(QStringLiteral("shortcut-filter"), QStringLiteral("reset"));
        QCOMPARE(panelItem(QStringLiteral("mode")).value(QStringLiteral("value")).toString(),
                 QStringLiteral("allowlist"));
        QVERIFY(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().isEmpty());
        QVERIFY(host.shortcutRules().defaultAction == ShortcutAction::Remote);
        QVERIFY(host.shortcutRules().rules.isEmpty());
        QVERIFY(host.isShortcutFilterActive());

        // Config has been persisted to disk.
        QFile configFile(m_configDir.filePath(QStringLiteral("config/shortcut-filter.json")));
        QVERIFY(configFile.open(QIODevice::ReadOnly));
        const QJsonObject saved = QJsonDocument::fromJson(configFile.readAll()).object();
        QCOMPARE(saved.value(QStringLiteral("mode")).toString(), QStringLiteral("allowlist"));
    }

    void pluginHostPersistenceAndToggle()
    {
        PluginHost& host = PluginHost::instance();

        host.setPluginEnabled(QStringLiteral("shortcut-filter"), false);
        QVERIFY(!pluginInfo().value(QStringLiteral("enabled")).toBool());
        QCOMPARE(pluginInfo().value(QStringLiteral("state")).toString(), QStringLiteral("disabled"));
        QVERIFY(!host.isShortcutFilterActive());

        host.setPluginEnabled(QStringLiteral("shortcut-filter"), true);
        QVERIFY(pluginInfo().value(QStringLiteral("enabled")).toBool());
        QCOMPARE(pluginInfo().value(QStringLiteral("state")).toString(), QStringLiteral("running"));
        QVERIFY(host.isShortcutFilterActive());

        // Add a rule, shut the host down and initialize again: the rule must
        // come back from the persisted config file.
        host.setUiValue(QStringLiteral("shortcut-filter"), QStringLiteral("add_combo"), QStringLiteral("Alt+Tab"));
        QVERIFY(host.shortcutRules().rules.contains(shortcutKey(ModAlt, 0x09)));

        host.shutdown();
        host.initialize();
        QVERIFY(host.isShortcutFilterActive());
        QVERIFY(host.shortcutRules().defaultAction == ShortcutAction::Remote);
        QVERIFY2(host.shortcutRules().rules.contains(shortcutKey(ModAlt, 0x09)),
                 "rule was not restored from plugin config");
        QCOMPARE(panelItem(QStringLiteral("rules")).value(QStringLiteral("value")).toList().size(), 1);

        // Clean up config so the next test run isn't affected (the temp dir
        // would be removed anyway, but keep the shutdown path exercised).
        host.triggerAction(QStringLiteral("shortcut-filter"), QStringLiteral("reset"));
    }

    void hudTextFromPanelItems()
    {
        PluginHost& host = PluginHost::instance();
        QVERIFY(host.hudText().contains(QStringLiteral("Shortcut filter:")));
        QVERIFY(!host.hudText().contains(QStringLiteral("[streaming]")));

        host.dispatchEvent(QStringLiteral("session_connecting"),
                           QJsonObject{{QStringLiteral("host"), QStringLiteral("test-pc")},
                                       {QStringLiteral("app"), QStringLiteral("Desktop")}});
        QTRY_VERIFY(host.hudText().contains(QStringLiteral("[streaming]")));

        host.dispatchEvent(QStringLiteral("session_disconnected"), QJsonObject{});
        QTRY_VERIFY(!host.hudText().contains(QStringLiteral("[streaming]")));
    }

    // Optional live integration test: requires a running MoonlightHostAgent on
    // 127.0.0.1:47600 and MOONLIGHT_TEST_AGENT_TOKEN in the environment.
    void hostBridgeAgainstLocalAgent()
    {
        const QByteArray token = qgetenv("MOONLIGHT_TEST_AGENT_TOKEN");
        if (token.isEmpty()) {
            QSKIP("MOONLIGHT_TEST_AGENT_TOKEN not set; skipping live HostBridge test");
        }

        HostBridge& bridge = HostBridge::instance();
        QSignalSpy stateSpy(&bridge, &HostBridge::stateChanged);
        QSignalSpy cursorSpy(&bridge, &HostBridge::cursorStateReceived);
        QString error;
        QVERIFY2(bridge.connectToAgent(QStringLiteral("127.0.0.1"), 47600,
                                       QString::fromLatin1(token), &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(bridge.isConnected(), 5000);
        QVERIFY(stateSpy.count() >= 1);
        QVERIFY(bridge.capabilities().contains(QStringLiteral("cursor.state")));

        QVERIFY(bridge.sendRequest(QStringLiteral("cursor.subscribe"),
                                   QJsonObject{{QStringLiteral("enable"), true},
                                               {QStringLiteral("rateHz"), 30}}));
        QTRY_VERIFY_WITH_TIMEOUT(cursorSpy.count() > 0, 3000);
        QVERIFY(bridge.lastCursorState().contains(QStringLiteral("visible")));
        QVERIFY(bridge.lastCursorState().contains(QStringLiteral("isTransparent")));
        QVERIFY(bridge.lastCursorState().contains(QStringLiteral("processName")));

        bridge.disconnectFromAgent();
        QTRY_VERIFY_WITH_TIMEOUT(!bridge.isConnected(), 3000);
    }
};

QTEST_GUILESS_MAIN(PluginTests)
#include "test_main.moc"
