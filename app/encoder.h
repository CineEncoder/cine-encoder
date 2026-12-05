/***********************************************************************

                          C I N E   E N C O D E R
                                JULY, 2020
                            COPYRIGHT (C) 2020

 FILE: encoder.h
 COMMENT:
 LICENSE: GNU General Public License v3.0

***********************************************************************/

#ifndef ENCODER_H
#define ENCODER_H

#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <memory>
#include "ffmpegworker.h"
#include <QVector>
#include "constants.h"


using namespace Constants;

class Encoder : public QObject
{
    Q_OBJECT
public:
    explicit Encoder(QObject *parent = nullptr);
    ~Encoder();

    void initEncoding(const QString  &temp_file,
                      const QString  &input_file,
                      const QString  &output_file,
                      const QString  &_width,
                      const QString  &_height,
                      const QString  &_fps,
                      const double   &_startTime,
                      const double   &_endTime,
                      const double   &_dur,
                      const QString  &container,
                      QString        globalTitle,
                      QVector<QString>  _cur_param,
                      const QString  (&_hdr)[11],
                      Data           data,
                      int            *_fr_count,
                      int            streamCutting);

    EncodingState getEncodingState();
    void pauseEncoding();
    void resumeEncoding();
    void stopEncoding();
    void killEncoding();

    signals:
    void onEncodingMode(const QString &mode);
    void onEncodingStarted();
    void onEncodingInitError(const QString &_message);
    void onEncodingProgress(const int percent, const float rem_time);
    void onEncodingLog(const QString &log);
    void onEncodingAborted();
    void onEncodingError(const QString &_error_message, bool popup = false);
    void onEncodingCompleted();

private:
    bool    _flag_two_pass,
            _flag_hdr,
            _mux_mode;

    FFmpegJob m_job;
    FFmpegJob m_muxJob;
    QStringList m_metadataArguments;
    QString _temp_file, _message, _error_message;

    // MKVToolNix remains a separate metadata editor. FFmpeg runs in-process.
    QProcess *m_metadataProcess;
    FFmpegWorker *m_worker;
    std::unique_ptr<QTemporaryDir> m_passDirectory;
    bool m_active = false;
    bool m_stopping = false;
    bool m_paused = false;

private slots:
    void encode();
    void add_metadata();
    void metadataLog();
    void completed(int);
    void abort();
};

#endif // ENCODER_H
