#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPoint>
#include <QQueue>
#include <QtGlobal>

class QTimer;

// Low-overhead Windows cursor / foreground-window sampler used by the Host
// Agent. Runs on the agent's main thread only while a client is subscribed.
class CursorMonitor : public QObject
{
    Q_OBJECT

public:
    explicit CursorMonitor(QObject* parent = nullptr);

    void start(int rateHz = 30);
    void stop();
    bool isRunning() const;
    QJsonObject currentState() const { return m_lastState; }

signals:
    void cursorStateChanged(const QJsonObject& state);

private:
    void sample();
    bool isCursorTransparent(quintptr cursorHandle);

    QTimer* m_timer = nullptr;
    QJsonObject m_lastState;
    QByteArray m_lastSerialized;
    qint64 m_lastEmitMs = 0;

    // Center-reset heuristic: count jumps into the primary screen center
    // within a sliding one-second window.
    QQueue<qint64> m_centerResets;
    QPoint m_lastPos;
    bool m_haveLastPos = false;

    QHash<quintptr, bool> m_transparentCursorCache;
};
