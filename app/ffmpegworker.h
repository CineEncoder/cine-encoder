// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FFMPEGWORKER_H
#define FFMPEGWORKER_H

#include "ffmpegjob.h"
#include <QMutex>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <QWaitCondition>
#include <atomic>

enum class EncodingState { NotRunning, Running };

class FFmpegWorker : public QThread
{
    Q_OBJECT
public:
    enum Result { Success, Failed, Cancelled };
    explicit FFmpegWorker(QObject *parent = nullptr);
    ~FFmpegWorker() override;
    void startJob(const FFmpegJob &job, bool paused = false);
    void pause();
    void resume();
    void cancel();
    bool checkpoint();
    bool isCancelled() const { return m_cancelled.load(); }
    Result result() const { return m_result; } // Read after QThread::finished.
    QString errorString() const { return m_error; }

    static bool thumbnail(const QString &input, const QString &output,
                          double seconds, int width, bool keyframesOnly,
                          QString *error = nullptr);

signals:
    void progress(int percent, float remainingSeconds);
    void log(const QString &message);

protected:
    void run() override;

private:
    FFmpegJob m_job;
    std::atomic<bool> m_cancelled{false};
    QMutex m_mutex;
    QWaitCondition m_resume;
    bool m_paused = false;
    Result m_result = Success;
    QString m_error;
};

#endif
