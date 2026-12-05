/***********************************************************************

                          C I N E   E N C O D E R
                                JULY, 2020
                            COPYRIGHT (C) 2020

 FILE: encoderstream.cpp
 COMMENT:
 LICENSE: GNU General Public License v3.0

***********************************************************************/

#include "encoderstream.h"
#include "tables.h"
#include <QFileInfo>

EncoderStream::EncoderStream(QObject *parent) :
    QObject(parent)
{
    m_worker = new FFmpegWorker(this);
    connect(m_worker, &FFmpegWorker::progress, this, &EncoderStream::onEncodingProgress);
    connect(m_worker, &FFmpegWorker::log, this, &EncoderStream::onEncodingLog);
    connect(m_worker, &QThread::finished, this, [this]() {
        m_worker->wait();
        if (m_stopping || m_worker->result() == FFmpegWorker::Cancelled) abort();
        else {
            m_error_message = m_worker->errorString();
            completed(m_worker->result() == FFmpegWorker::Success ? 0 : 1);
        }
    });
}

EncoderStream::~EncoderStream()
{
    m_worker->disconnect(this);
    m_worker->cancel();
    m_worker->wait();
}

/************************************************
** Encoder
************************************************/

void EncoderStream::initEncoding(StreamData *data,
                                 EncoderAudioParam *aParam,
                                 EncoderSubtParam *sParam)
{
    if (m_active) return;
    if (!data || data->duration <= 0.f) {
        emit onEncodingInitError(tr("The file does not contain duration information!\nSelect the correct input file!"));
        return;
    }
    m_stopping = false;
    m_error_message.clear();
    try {
        Tables tables;
        FFmpegJob job;
        job.inputs.append(FFmpegJob::Input(data->input_file, 0,
                                          {{"probesize", "100M"}, {"analyzeduration", "50M"}}));
        job.duration = data->duration;
        job.copyMetadata = false;
        job.copyChapters = false;
        const bool audio = data->cont_type == ContentType::Audio;
        const auto type = audio ? FFmpegJob::MediaType::Audio : FFmpegJob::MediaType::Subtitle;
        job.streams.append(FFmpegJob::StreamMapping(0, type, data->stream));
        QString extension;
        if (audio) {
            job.audio = tables.audioSettings(tables.arr_acodec_sep[aParam->AUDIO_CODEC],
                                            aParam->AUDIO_BITRATE, aParam->AUDIO_SAMPLING, aParam->AUDIO_CHANNELS);
            extension = aParam->AUDIO_CONTAINER.toLower();
        } else {
            job.subtitle = tables.subtitleSettings(sParam->SUBT_CODEC);
            extension = sParam->SUBT_CONTAINER.toLower();
        }
        const QFileInfo destination(data->output_file);
        job.output = destination.absolutePath() + '/' + destination.completeBaseName()
                   + '_' + QString::number(data->stream) + '.' + extension;
        emit onEncodingProgress(0, 0.0f);
        m_active = true;
        m_worker->startJob(job);
        emit onEncodingStarted();
    } catch (const std::exception &error) {
        m_active = false;
        emit onEncodingError(QString::fromUtf8(error.what()));
    }
}

EncodingState EncoderStream::getEncodingState()
{
    return m_active ? EncodingState::Running : EncodingState::NotRunning;
}

void EncoderStream::pauseEncoding() { m_worker->pause(); }
void EncoderStream::resumeEncoding() { m_worker->resume(); }

void EncoderStream::stopEncoding()
{
    if (!m_active) return;
    m_stopping = true;
    m_worker->cancel();
}

void EncoderStream::killEncoding()
{
    stopEncoding();
    m_worker->wait();
}

void EncoderStream::completed(int exit_code)
{
    m_active = false;
    if (exit_code == 0) {
        emit onEncodingProgress(100, 0.0f);
        emit onEncodingCompleted();
    } else
        emit onEncodingError(m_error_message);
}

void EncoderStream::abort()
{
    m_active = false;
    emit onEncodingAborted();
}
