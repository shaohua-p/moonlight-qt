#include "cursor_monitor.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRect>
#include <QTimer>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <cmath>
#include <vector>

namespace {

QString windowTitle(HWND hwnd)
{
    wchar_t buffer[512];
    const int len = GetWindowTextW(hwnd, buffer, int(std::size(buffer)));
    return QString::fromWCharArray(buffer, len > 0 ? len : 0);
}

QString processBaseName(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return QString();

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return QString();
    wchar_t path[1024];
    DWORD size = DWORD(std::size(path));
    QString name;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) {
        const QString full = QString::fromWCharArray(path, int(size));
        const int slash = full.lastIndexOf(QLatin1Char('\\'));
        name = slash >= 0 ? full.mid(slash + 1) : full;
    }
    CloseHandle(process);
    return name;
}

bool windowIsFullscreen(HWND hwnd)
{
    RECT windowRect;
    if (!GetWindowRect(hwnd, &windowRect)) return false;
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return false;
    return windowRect.left <= mi.rcMonitor.left && windowRect.top <= mi.rcMonitor.top &&
           windowRect.right >= mi.rcMonitor.right && windowRect.bottom >= mi.rcMonitor.bottom;
}

} // namespace

CursorMonitor::CursorMonitor(QObject* parent) : QObject(parent)
{
    m_timer = new QTimer(this);
    m_timer->setInterval(33); // 30 Hz sampling
    connect(m_timer, &QTimer::timeout, this, &CursorMonitor::sample);
}

void CursorMonitor::start(int rateHz)
{
    if (rateHz < 1) rateHz = 1;
    if (rateHz > 60) rateHz = 60;
    m_timer->setInterval(qMax(16, 1000 / rateHz));
    m_lastSerialized.clear();
    m_haveLastPos = false;
    m_centerResets.clear();
    m_lastEmitMs = 0;
    m_timer->start();
    sample(); // populate currentState() immediately and emit an initial state
}

void CursorMonitor::stop()
{
    m_timer->stop();
}

bool CursorMonitor::isRunning() const
{
    return m_timer->isActive();
}

bool CursorMonitor::isCursorTransparent(quintptr cursorHandle)
{
    const auto cached = m_transparentCursorCache.constFind(cursorHandle);
    if (cached != m_transparentCursorCache.constEnd()) return cached.value();

    bool transparent = false;
    HCURSOR hcursor = reinterpret_cast<HCURSOR>(cursorHandle);
    ICONINFO iconInfo = {};
    if (hcursor != nullptr && GetIconInfo(hcursor, &iconInfo)) {
        if (iconInfo.hbmColor != nullptr) {
            BITMAP bitmap = {};
            if (GetObjectW(iconInfo.hbmColor, sizeof(bitmap), &bitmap) != 0 &&
                bitmap.bmWidth > 0 && bitmap.bmHeight > 0 &&
                bitmap.bmWidth <= 256 && bitmap.bmHeight <= 256) {
                const int w = bitmap.bmWidth;
                const int h = std::abs(bitmap.bmHeight);
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = w;
                bi.bmiHeader.biHeight = -h;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                std::vector<DWORD> pixels(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
                HDC screenDc = GetDC(nullptr);
                const int copied = screenDc != nullptr
                                       ? GetDIBits(screenDc, iconInfo.hbmColor, 0, UINT(h),
                                                   pixels.data(), &bi, DIB_RGB_COLORS)
                                       : 0;
                if (screenDc != nullptr) ReleaseDC(nullptr, screenDc);
                if (copied == h) {
                    bool anyAlpha = false;
                    for (DWORD pixel : pixels) {
                        if ((pixel >> 24) != 0) {
                            anyAlpha = true;
                            break;
                        }
                    }
                    transparent = !anyAlpha;
                }
            }
        }
        if (iconInfo.hbmColor != nullptr) DeleteObject(iconInfo.hbmColor);
        if (iconInfo.hbmMask != nullptr) DeleteObject(iconInfo.hbmMask);
    }

    if (m_transparentCursorCache.size() > 256) m_transparentCursorCache.clear();
    m_transparentCursorCache.insert(cursorHandle, transparent);
    return transparent;
}

void CursorMonitor::sample()
{
    QJsonObject state;

    CURSORINFO cursorInfo = {};
    cursorInfo.cbSize = sizeof(cursorInfo);
    bool visible = false;
    bool transparent = false;
    if (GetCursorInfo(&cursorInfo)) {
        visible = (cursorInfo.flags & CURSOR_SHOWING) != 0 && cursorInfo.hCursor != nullptr;
        if (visible) {
            transparent = isCursorTransparent(reinterpret_cast<quintptr>(cursorInfo.hCursor));
        }
    }
    state.insert(QStringLiteral("visible"), visible);
    state.insert(QStringLiteral("isTransparent"), transparent);

    RECT clip;
    bool clipped = false;
    QJsonObject clipObject;
    if (GetClipCursor(&clip)) {
        const QRect clipRect(clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top);
        const QRect virtualScreen(GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                                  GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
        clipped = clipRect != virtualScreen;
        clipObject.insert(QStringLiteral("x"), clipRect.x());
        clipObject.insert(QStringLiteral("y"), clipRect.y());
        clipObject.insert(QStringLiteral("width"), clipRect.width());
        clipObject.insert(QStringLiteral("height"), clipRect.height());
    }
    state.insert(QStringLiteral("clipped"), clipped);
    state.insert(QStringLiteral("clipRect"), clipObject);

    HWND foreground = GetForegroundWindow();
    state.insert(QStringLiteral("windowTitle"), foreground != nullptr ? windowTitle(foreground) : QString());
    state.insert(QStringLiteral("processName"), foreground != nullptr ? processBaseName(foreground) : QString());
    state.insert(QStringLiteral("isFullscreen"), foreground != nullptr && windowIsFullscreen(foreground));

    // Center-reset heuristic: cursor jumped from outside the center zone into
    // the primary monitor's center within the last second.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    POINT pt;
    if (GetCursorPos(&pt)) {
        const QPoint current(pt.x, pt.y);
        const int cx = GetSystemMetrics(SM_CXSCREEN) / 2;
        const int cy = GetSystemMetrics(SM_CYSCREEN) / 2;
        const double distToCenter = std::hypot(double(current.x() - cx), double(current.y() - cy));
        if (m_haveLastPos) {
            const double lastDist = std::hypot(double(m_lastPos.x() - cx), double(m_lastPos.y() - cy));
            if (distToCenter < 8.0 && lastDist > 40.0) {
                m_centerResets.enqueue(now);
            }
        }
        m_lastPos = current;
        m_haveLastPos = true;
    }
    while (!m_centerResets.isEmpty() && now - m_centerResets.head() > 1000) {
        m_centerResets.dequeue();
    }
    state.insert(QStringLiteral("centerResetRate"), m_centerResets.size());

    const QByteArray serialized = QJsonDocument(state).toJson(QJsonDocument::Compact);
    if (serialized == m_lastSerialized) return;
    if (now - m_lastEmitMs < 50) return; // state throttling: at most 20 Hz emitted
    m_lastSerialized = serialized;
    m_lastEmitMs = now;
    m_lastState = state;
    emit cursorStateChanged(m_lastState);
}
