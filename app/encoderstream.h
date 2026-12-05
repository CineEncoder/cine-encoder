/***********************************************************************

                          C I N E   E N C O D E R
                                JULY, 2020
                            COPYRIGHT (C) 2020

 FILE: encoderstream.h
 COMMENT:
 LICENSE: GNU General Public License v3.0

***********************************************************************/

#ifndef ENCODERSTREAM_H
#define ENCODERSTREAM_H

#include <QObject>
#include "ffmpegworker.h"
#include <QVector>
#include "constants.h"


using namespace Constants;

class EncoderStream : public QObject
{
    Q_OBJECT
public:
    explicit EncoderStream(QObject *parent = nullptr);
    ~EncoderStream();

    void initEncoding(StreamData *data,
                      EncoderAudioParam *aParam,
                      EncoderSubtParam *sParam);

    EncodingState getEncodingState();
    void pauseEncoding();
    void resumeEncoding();
    void stopEncoding();
    void killEncoding();

    signals:
    void onEncodingStarted();
    void onEncodingInitError(const QString &_message);
    void onEncodingProgress(const int percent, const float rem_time);
    void onEncodingLog(const QString &log);
    void onEncodingAborted();
    void onEncodingError(const QString &_error_message, bool popup = false);
    void onEncodingCompleted();

private:
    QString m_error_message;
    FFmpegWorker *m_worker;
    bool m_active = false;
    bool m_stopping = false;

private slots:
    void completed(int);
    void abort();
};

#endif // ENCODERSTREAM_H
