-- Moonlight 游戏鼠标模式自动切换插件 (Plugin API 1.0, Phase 2)
--
-- 依赖 Host Agent 的 cursor.state 推送：
--   visible / isTransparent / clipped / centerResetRate / processName /
--   windowTitle / isFullscreen
-- 默认 auto_switch 关闭，只在用户显式开启时按保守规则切换绝对/相对鼠标模式。
-- 需要 Host Agent 在运行并已配置 host/port/token（面板中填写，或由脚本写入配置）。

local PANEL_ID = "game-cursor-auto"

local host = moonlight.config.get("agent_host", "")
local port = tonumber(moonlight.config.get("agent_port", 47600)) or 47600
local token = moonlight.config.get("agent_token", "")
local auto_switch = moonlight.config.get("auto_switch", false) == true

local connected = false
local last_state = nil
local last_mode = ""

local function host_status_text()
    if connected then
        return "Host Agent 已连接"
    end
    if host ~= "" and token ~= "" then
        return "Host Agent 未连接（点击“保存并连接”）"
    end
    return "未配置 Host Agent（请填 host / port / token）"
end

local function cursor_status_text()
    if last_state == nil then
        return "光标状态：等待 Host Agent 推送"
    end
    local parts = {}
    table.insert(parts, last_state.visible and "可见" or "隐藏")
    if last_state.isTransparent then table.insert(parts, "透明") end
    if last_state.clipped then table.insert(parts, "被裁剪") end
    if (last_state.centerResetRate or 0) > 0 then
        table.insert(parts, "回中 " .. tostring(last_state.centerResetRate) .. "/s")
    end
    if last_state.processName and last_state.processName ~= "" then
        table.insert(parts, last_state.processName)
    end
    return "光标：" .. table.concat(parts, " · ")
end

-- HUD text uses the embedded ASCII pixel font, so keep it English.
local function hud_summary_text()
    if last_state == nil then
        return connected and "Game cursor: waiting for cursor.state" or "Game cursor: agent offline"
    end
    local parts = {
        "Game cursor:",
        last_state.visible and "visible" or "hidden",
    }
    if last_state.isTransparent then table.insert(parts, "transparent") end
    if last_state.clipped then table.insert(parts, "clipped") end
    if (last_state.centerResetRate or 0) > 0 then
        table.insert(parts, "center=" .. tostring(last_state.centerResetRate) .. "/s")
    end
    if last_state.processName and last_state.processName ~= "" then
        table.insert(parts, last_state.processName)
    end
    return table.concat(parts, " ")
end

local function publish_status()
    moonlight.ui.set_value(PANEL_ID, "status", host_status_text())
    moonlight.ui.set_value(PANEL_ID, "cursor_status", cursor_status_text())
    moonlight.ui.set_value(PANEL_ID, "hud_summary", hud_summary_text())
    moonlight.ui.set_value(PANEL_ID, "mode_status",
        last_mode ~= "" and ("最近切换：" .. last_mode) or "最近切换：未触发")
    moonlight.ui.set_value(PANEL_ID, "auto_switch", auto_switch)
end

local function save_config()
    moonlight.config.set("agent_host", host)
    moonlight.config.set("agent_port", port)
    moonlight.config.set("agent_token", token)
    moonlight.config.set("auto_switch", auto_switch)
end

local function connect_agent()
    if host == "" or token == "" then
        moonlight.ui.notify("warn", "请先填写 Host Agent 地址与配对 Token")
        return
    end
    moonlight.ui.set_value(PANEL_ID, "status", "连接中…")
    local ok, err = moonlight.host.connect({ host = host, port = port, token = token })
    if not ok then
        moonlight.log.warn("host.connect failed: " .. tostring(err))
        moonlight.ui.set_value(PANEL_ID, "status", "连接失败: " .. tostring(err))
    end
end

local function set_mode(mode)
    local ok = moonlight.mouse.set_mode(mode)
    if ok then
        last_mode = mode
        moonlight.log.info("mouse mode -> " .. mode)
    else
        moonlight.log.warn("mouse mode switch failed (no active input handler?)")
        moonlight.ui.notify("warn", "当前没有活动的串流会话，无法切换鼠标模式")
    end
    publish_status()
end

local function evaluate_auto(s)
    if not auto_switch then return end
    local want = nil
    if s.visible == false or s.clipped == true or (s.centerResetRate or 0) >= 2 then
        want = "relative"
    elseif s.visible == true and not s.clipped and (s.centerResetRate or 0) == 0 then
        want = "absolute"
    end
    if want ~= nil and want ~= last_mode then
        set_mode(want)
    end
end

moonlight.ui.panel({
    id = PANEL_ID,
    title = "游戏鼠标模式自动切换",
    items = {
        { id = "status", type = "status", label = "Host Agent", value = host_status_text() },
        { id = "cursor_status", type = "status", label = "远端光标", value = cursor_status_text() },
        { id = "hud_summary", type = "status", label = "HUD", value = hud_summary_text(), hud = true },
        { id = "mode_status", type = "status", label = "鼠标模式", value = "最近切换：未触发" },
        { id = "agent_host", type = "text", label = "Host Agent 地址（Tailscale IP / 主机名）", value = host },
        { id = "agent_port", type = "text", label = "端口", value = tostring(port) },
        { id = "agent_token", type = "text", label = "配对 Token", value = token },
        { id = "save_connect", type = "button", label = "保存并连接 Host Agent" },
        { id = "auto_switch", type = "toggle", label = "自动切换鼠标模式（按光标状态启发式）", value = auto_switch },
        { id = "set_relative", type = "button", label = "设为相对鼠标（游戏）" },
        { id = "set_absolute", type = "button", label = "设为绝对鼠标（远程桌面）" },
    },
})

moonlight.on("ui_changed", function(ev)
    if ev.item == "agent_host" then
        host = tostring(ev.value or "")
        save_config()
    elseif ev.item == "agent_port" then
        local p = tonumber(ev.value)
        if p and p > 0 and p < 65536 then port = math.floor(p); save_config() end
    elseif ev.item == "agent_token" then
        token = tostring(ev.value or "")
        save_config()
    elseif ev.item == "auto_switch" then
        auto_switch = ev.value == true
        save_config()
        publish_status()
        if auto_switch and last_state ~= nil then evaluate_auto(last_state) end
    end
end)

moonlight.on("ui_action", function(ev)
    if ev.item == "save_connect" then
        save_config()
        connect_agent()
    elseif ev.item == "set_relative" then
        set_mode("relative")
    elseif ev.item == "set_absolute" then
        set_mode("absolute")
    end
end)

moonlight.on("host_connected", function(ev)
    connected = true
    publish_status()
    moonlight.log.info("host connected; requesting cursor subscription")
    moonlight.host.request("cursor.subscribe", { enable = true, rateHz = 30 })
end)

moonlight.on("host_disconnected", function(ev)
    connected = false
    last_state = nil
    publish_status()
    moonlight.log.info("host disconnected")
end)

moonlight.on("host_cursor_state", function(ev)
    last_state = ev
    publish_status()
    evaluate_auto(ev)
end)

moonlight.on("session_connected", function(ev)
    if connected then
        moonlight.host.request("cursor.subscribe", { enable = true, rateHz = 30 })
    elseif host ~= "" and token ~= "" then
        connect_agent()
    end
end)

if host ~= "" and token ~= "" then
    connect_agent()
end
moonlight.log.info("game-cursor-auto ready")
