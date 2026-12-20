-- Moonlight 系统快捷键过滤插件 (Plugin API 1.0)
--
-- 两种模式：
--   allowlist（白名单放行）：系统快捷键默认捕获给远端；列表内的快捷键放行给本地系统。
--                              这是 Moonlight “捕获系统快捷键”功能的超集，默认模式。
--   blocklist（黑名单捕获）：系统快捷键默认交给本地系统；仅列表内的快捷键捕获给远端。
--
-- 规则列表里的写法示例：Alt+Tab、Alt+Esc、Win+G、Win+D、Ctrl+Shift+Esc、F11。
-- Ctrl+Alt+Del 与 Win+L 由 Windows 安全桌面处理，WH_KEYBOARD_LL 无法拦截。

local PANEL_ID = "shortcut-filter"
local MODE_ALLOWLIST = "allowlist"
local MODE_BLOCKLIST = "blocklist"

local function trim(s)
    return (s:gsub("^%s+", ""):gsub("%s+$", ""))
end

local function is_valid_mode(mode)
    return mode == MODE_ALLOWLIST or mode == MODE_BLOCKLIST
end

local mode = moonlight.config.get("mode", MODE_ALLOWLIST)
if not is_valid_mode(mode) then
    mode = MODE_ALLOWLIST
end

local rules = {}
local seen = {}

local function rebuild_seen()
    seen = {}
    for _, combo in ipairs(rules) do
        seen[combo] = true
    end
end

-- Validate/deduplicate a list of combo strings coming from the UI or config.
local function sanitize_list(value)
    local result = {}
    local localSeen = {}
    if type(value) == "table" then
        for _, raw in ipairs(value) do
            if type(raw) == "string" then
                local combo = trim(raw)
                if combo ~= "" and not localSeen[combo] then
                    if moonlight.input.is_valid_shortcut(combo) then
                        table.insert(result, combo)
                        localSeen[combo] = true
                    else
                        moonlight.log.warn("忽略无法识别的快捷键: " .. combo)
                    end
                end
            end
        end
    end
    return result
end

rules = sanitize_list(moonlight.config.get("rules", {}))
rebuild_seen()
local streaming = false

local function status_text()
    local suffix = streaming and " · 串流中" or ""
    if mode == MODE_ALLOWLIST then
        return string.format("白名单放行 · %d 条规则%s（系统快捷键默认捕获给远端）", #rules, suffix)
    end
    return string.format("黑名单捕获 · %d 条规则%s（系统快捷键默认放行给本地）", #rules, suffix)
end

-- The in-stream HUD uses the embedded pixel font (ASCII only), so it gets its
-- own short English summary line while the settings panel keeps Chinese text.
local function hud_summary_text()
    local label = (mode == MODE_ALLOWLIST) and "allowlist" or "blocklist"
    return string.format("Shortcut filter: %s, %d rule(s)%s", label, #rules,
                         streaming and " [streaming]" or "")
end

local function save_config()
    moonlight.config.set("mode", mode)
    moonlight.config.set("rules", rules)
end

local function apply_rules()
    local default_action = (mode == MODE_ALLOWLIST) and "remote" or "local"
    local rule_action = (mode == MODE_ALLOWLIST) and "local" or "remote"

    local spec = { default_action = default_action, rules = {} }
    for _, combo in ipairs(rules) do
        table.insert(spec.rules, { combo = combo, action = rule_action })
    end

    local ok, err = moonlight.input.set_shortcut_rules(spec)
    if not ok then
        moonlight.log.error("应用快捷键规则失败: " .. tostring(err))
        moonlight.ui.set_value(PANEL_ID, "status", "规则应用失败: " .. tostring(err))
        return false
    end
    return true
end

local function publish_state()
    moonlight.ui.set_value(PANEL_ID, "mode", mode)
    moonlight.ui.set_value(PANEL_ID, "rules", rules)
    moonlight.ui.set_value(PANEL_ID, "status", status_text())
    moonlight.ui.set_value(PANEL_ID, "hud_summary", hud_summary_text())
end

-- Declarative panel: rendered natively by app/gui/PluginPanel.qml.
moonlight.ui.panel({
    id = PANEL_ID,
    title = "系统快捷键过滤",
    items = {
        {
            id = "status",
            type = "status",
            label = "当前状态",
            value = status_text(),
        },
        { id = "hud_summary", type = "status", label = "HUD", value = hud_summary_text(), hud = true },
        {
            id = "mode",
            type = "select",
            label = "过滤模式",
            value = mode,
            options = {
                { value = MODE_ALLOWLIST, label = "白名单放行：默认捕获给远端，列表内放行本地" },
                { value = MODE_BLOCKLIST, label = "黑名单捕获：默认放行本地，仅列表内捕获给远端" },
            },
        },
        {
            id = "rules",
            type = "list",
            label = "例外快捷键列表",
            value = rules,
            placeholder = "例如 Alt+Tab、Win+G",
        },
        {
            id = "add_combo",
            type = "keybind",
            label = "录入快捷键",
            value = "",
            placeholder = "点击后按下组合键",
        },
        {
            id = "reset",
            type = "button",
            label = "恢复默认配置（白名单放行、清空规则）",
        },
    },
})

moonlight.on("ui_changed", function(ev)
    local item = ev.item
    local value = ev.value

    if item == "mode" then
        if type(value) ~= "string" or not is_valid_mode(value) or value == mode then
            return
        end
        mode = value
        save_config()
        apply_rules()
        publish_state()

    elseif item == "rules" then
        rules = sanitize_list(value)
        rebuild_seen()
        save_config()
        apply_rules()
        publish_state()

    elseif item == "add_combo" then
        local combo = (type(value) == "string") and trim(value) or ""
        if combo ~= "" then
            if not moonlight.input.is_valid_shortcut(combo) then
                moonlight.ui.notify("warn", "无法识别的快捷键：" .. combo .. "（示例：Alt+Tab、Win+G）")
            elseif seen[combo] then
                moonlight.ui.notify("info", combo .. " 已经在列表中")
            else
                table.insert(rules, combo)
                seen[combo] = true
                save_config()
                if apply_rules() then
                    moonlight.ui.notify("info", "已添加规则：" .. combo)
                end
                publish_state()
            end
        end
        -- The keybind control is a one-shot recorder: clear it after use.
        moonlight.ui.set_value(PANEL_ID, "add_combo", "")

    elseif item == "reset" then
        -- Button items normally arrive through ui_action; accept them here too.
    end
end)

moonlight.on("ui_action", function(ev)
    if ev.item == "reset" then
        mode = MODE_ALLOWLIST
        rules = {}
        rebuild_seen()
        save_config()
        apply_rules()
        publish_state()
        moonlight.ui.notify("info", "已恢复默认配置")
    end
end)

moonlight.on("session_connecting", function(ev)
    streaming = true
    publish_state()
    moonlight.log.info("session connecting: " .. tostring(ev.host) .. " / " .. tostring(ev.app))
end)

moonlight.on("session_disconnecting", function(ev)
    streaming = false
    publish_state()
    moonlight.log.info("session disconnecting: " .. tostring(ev.app))
end)

moonlight.on("session_disconnected", function(ev)
    streaming = false
    publish_state()
end)

moonlight.on("app_changed", function(ev)
    moonlight.log.info("app changed: " .. tostring(ev.app))
end)

-- Install the rule table at plugin startup. Even an empty allowlist is
-- meaningful: it makes the host install its own capture hook that behaves
-- like Moonlight's built-in system-key capture, ready for rules to be added.
save_config()
apply_rules()
publish_state()
moonlight.log.info("shortcut-filter ready (" .. mode .. ", " .. tostring(#rules) .. " rules)")
