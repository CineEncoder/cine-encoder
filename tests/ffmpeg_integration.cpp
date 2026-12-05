// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpegworker.h"
#include "encoder.h"
#include "encoderstream.h"
#include "tables.h"
#include <QDataStream>
#include <QFile>
#include <QImage>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <atomic>
#include <cmath>
#include <stdexcept>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mastering_display_metadata.h>
}

class FFmpegIntegration : public QObject {
    Q_OBJECT
    using MediaType = FFmpegJob::MediaType;
    using StreamOptions = FFmpegJob::StreamOptions;
    using Pass = FFmpegJob::Pass;
    QTemporaryDir directory;
    QString video, audio, subtitles, combined;
    QString lastError;

    FFmpegJob videoJob(const QString &output, const QString &codec) const {
        FFmpegJob job;
        job.inputs.append(FFmpegJob::Input(video));
        job.streams = {{0, MediaType::Video, 0}};
        job.video = StreamOptions(codec);
        job.output = output;
        return job;
    }

    bool execute(const FFmpegJob &job) {
        FFmpegWorker worker;
        QSignalSpy progress(&worker, &FFmpegWorker::progress);
        QSignalSpy finished(&worker, &QThread::finished);
        worker.startJob(job);
        if (!finished.wait(30000)) { lastError = "Worker timed out"; return false; }
        worker.wait();
        lastError = worker.errorString();
        return worker.result() == FFmpegWorker::Success && !progress.isEmpty() && progress.last().at(0).toInt() == 100;
    }

    struct Media {
        AVFormatContext *context = nullptr;
        explicit Media(const QString &path) {
            if (avformat_open_input(&context, path.toUtf8().constData(), nullptr, nullptr) < 0
                || avformat_find_stream_info(context, nullptr) < 0)
                throw std::runtime_error("Cannot inspect media");
        }
        ~Media() { avformat_close_input(&context); }
    };

    int frames(const QString &path) {
        Media media(path);
        const AVCodec *codec = nullptr;
        int index = av_find_best_stream(media.context, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (index < 0) return -1;
        AVCodecContext *decoder = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(decoder, media.context->streams[index]->codecpar);
        if (avcodec_open2(decoder, codec, nullptr) < 0) { avcodec_free_context(&decoder); return -1; }
        AVFrame *frame = av_frame_alloc();
        AVPacket *packet = av_packet_alloc();
        int count = 0;
        auto drain = [&]() {
            int result;
            while ((result = avcodec_receive_frame(decoder, frame)) >= 0) {
                ++count;
                av_frame_unref(frame);
            }
            return result == AVERROR_EOF || result == AVERROR(EAGAIN);
        };
        bool valid = true;
        while (av_read_frame(media.context, packet) >= 0) {
            if (packet->stream_index == index)
                valid &= avcodec_send_packet(decoder, packet) >= 0 && drain();
            av_packet_unref(packet);
        }
        valid &= avcodec_send_packet(decoder, nullptr) >= 0 && drain();
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&decoder);
        return valid ? count : -1;
    }

private slots:
    void initTestCase() {
        QVERIFY(directory.isValid());
        // Raw fixtures deliberately require no ffmpeg/ffprobe executable.
        video = directory.filePath(QString::fromUtf8("видео input.y4m"));
        audio = directory.filePath("audio input.wav");
        subtitles = directory.filePath("captions.srt");
        combined = directory.filePath("combined.mkv");
        QFile y4m(video);
        QVERIFY(y4m.open(QIODevice::WriteOnly));
        y4m.write("YUV4MPEG2 W160 H90 F25:1 Ip A1:1 C420jpeg\n");
        for (int n = 0; n < 50; ++n) {
            y4m.write("FRAME\n");
            y4m.write(QByteArray(160 * 90, char(32 + n * 3)));
            y4m.write(QByteArray(160 * 90 / 2, char(128)));
        }
        y4m.close();
        QFile wav(audio);
        QVERIFY(wav.open(QIODevice::WriteOnly));
        QDataStream data(&wav);
        data.setByteOrder(QDataStream::LittleEndian);
        data.writeRawData("RIFF", 4); data << quint32(36 + 48000 * 2 * 4);
        data.writeRawData("WAVEfmt ", 8); data << quint32(16) << quint16(1) << quint16(2)
            << quint32(48000) << quint32(48000 * 4) << quint16(4) << quint16(16);
        data.writeRawData("data", 4); data << quint32(48000 * 2 * 4);
        for (int n = 0; n < 96000; ++n) {
            qint16 value = qint16(1000 * sin(n * 440.0 * 6.283185307 / 48000));
            data << value << value;
        }
        wav.close();
        QFile srt(subtitles);
        QVERIFY(srt.open(QIODevice::WriteOnly));
        srt.write("1\n00:00:00,100 --> 00:00:00,700\nFirst caption\n\n2\n00:00:00,800 --> 00:00:01,800\nSecond caption\n");
    }

    void transcodeExternalStreamsAndTrim() {
        auto job = videoJob(combined, "mpeg4");
        job.inputs[0].start = 0.4;
        job.inputs.append(FFmpegJob::Input(audio));
        job.inputs.append(FFmpegJob::Input(subtitles));
        job.streams += {{1, MediaType::Audio}, {2, MediaType::Subtitle}};
        job.video.options["b"] = "200000";
        job.video.filter = "scale=128:72,fps=15";
        job.video.pixelFormat = "yuv420p";
        job.audio = StreamOptions("aac", {}, {{"b", "96k"}});
        job.audio.filter = "aresample=44100";
        job.audio.channels = 1;
        job.subtitle = StreamOptions("ass");
        job.copyMetadata = job.copyChapters = false;
        job.metadata["title"] = "Library test";
        job.streams[1].metadata["language"] = "eng";
        job.streams[1].disposition = AV_DISPOSITION_DEFAULT;
        job.maxVideoFrames = 18;
        job.duration = 1.2;
        QVERIFY2(execute(job), qPrintable(lastError));
        Media media(combined);
        QCOMPARE(media.context->nb_streams, 3u);
        QCOMPARE(media.context->streams[0]->codecpar->width, 128);
        QCOMPARE(media.context->streams[0]->codecpar->height, 72);
        QCOMPARE(media.context->streams[1]->codecpar->sample_rate, 44100);
        QCOMPARE(media.context->streams[1]->codecpar->ch_layout.nb_channels, 1);
        QCOMPARE(media.context->streams[2]->codecpar->codec_id, AV_CODEC_ID_ASS);
        const auto *title = av_dict_get(media.context->metadata, "title", nullptr, 0);
        QVERIFY(title);
        QCOMPARE(QByteArray(title->value), QByteArray("Library test"));
        const auto *language = av_dict_get(media.context->streams[1]->metadata, "language", nullptr, 0);
        QVERIFY(language);
        QCOMPARE(QByteArray(language->value), QByteArray("eng"));
        QVERIFY(media.context->streams[1]->disposition & AV_DISPOSITION_DEFAULT);
        QCOMPARE(frames(combined), 18);
        QVERIFY(media.context->duration > 1100000 && media.context->duration < 1300000);
    }

    void remuxAndSubtitleConversion() {
        const QString output = directory.filePath("remux.mp4");
        FFmpegJob job;
        job.inputs.append(FFmpegJob::Input(combined));
        job.streams = {{0, MediaType::Video, 0}, {0, MediaType::Audio}, {0, MediaType::Subtitle}};
        job.subtitle = StreamOptions("mov_text");
        job.muxOptions["movflags"] = "+write_colr";
        job.output = output;
        QVERIFY2(execute(job), qPrintable(lastError));
        QCOMPARE(frames(output), 18);
        Media media(output);
        QCOMPARE(media.context->streams[2]->codecpar->codec_id, AV_CODEC_ID_MOV_TEXT);
        QVERIFY(av_dict_get(media.context->metadata, "title", nullptr, 0));
        const QString copied = directory.filePath("copied.mkv");
        job.subtitle = StreamOptions();
        job.muxOptions.clear();
        job.output = copied;
        QVERIFY2(execute(job), qPrintable(lastError));
        QCOMPARE(frames(copied), 18);
    }

    void separateTracks() {
        const QString output = directory.filePath("audio.flac");
        FFmpegJob job;
        job.inputs.append(FFmpegJob::Input(combined));
        job.streams = {{0, MediaType::Audio, 0}};
        job.audio = StreamOptions("flac");
        job.output = output;
        QVERIFY2(execute(job), qPrintable(lastError));
        Media media(output);
        QCOMPARE(media.context->nb_streams, 1u);
        QCOMPARE(media.context->streams[0]->codecpar->codec_id, AV_CODEC_ID_FLAC);
        const QString vtt = directory.filePath("captions.vtt");
        job.streams = {{0, MediaType::Subtitle, 0}};
        job.subtitle = StreamOptions("webvtt");
        job.output = vtt;
        QVERIFY2(execute(job), qPrintable(lastError));
        QFile captions(vtt);
        QVERIFY(captions.open(QIODevice::ReadOnly));
        QVERIFY(captions.readAll().contains("Second caption"));
    }

    void metadataFollowsStreamSelection() {
        const QString title = QString::fromUtf8("Название = \"original\"; A B \\ path");
        FFmpegJob job;
        job.inputs.append(FFmpegJob::Input(combined));
        // A missing optional track must not shift metadata onto another output.
        job.streams = {{0, MediaType::Audio, 7, true},
                       {0, MediaType::Audio, 0}, {0, MediaType::Audio, 0}};
        job.streams[0].metadata["title"] = "missing";
        job.streams[1].metadata = {{"title", title}, {"language", "rus"}};
        job.streams[1].disposition = 0;
        job.streams[2].metadata = {{"title", "Second track"}, {"language", "eng"}};
        job.streams[2].disposition = AV_DISPOSITION_DEFAULT;
        job.metadata["title"] = title;
        job.output = directory.filePath("selected tracks.mkv");
        QVERIFY2(execute(job), qPrintable(lastError));
        Media media(job.output);
        QCOMPARE(media.context->nb_streams, 2u);
        const auto *global = av_dict_get(media.context->metadata, "title", nullptr, 0);
        const auto *first = av_dict_get(media.context->streams[0]->metadata, "title", nullptr, 0);
        const auto *second = av_dict_get(media.context->streams[1]->metadata, "title", nullptr, 0);
        QVERIFY(global && first && second);
        QCOMPARE(QString::fromUtf8(global->value), title);
        QCOMPARE(QString::fromUtf8(first->value), title);
        QCOMPARE(QByteArray(second->value), QByteArray("Second track"));
        QVERIFY(!(media.context->streams[0]->disposition & AV_DISPOSITION_DEFAULT));
        QVERIFY(media.context->streams[1]->disposition & AV_DISPOSITION_DEFAULT);
    }

    void twoPass_data() {
        QTest::addColumn<QString>("codec");
        for (const QString codec : {QString("mpeg4"), QString("libx264"), QString("libx265"), QString("libvpx-vp9")})
            if (avcodec_find_encoder_by_name(codec.toUtf8().constData())) QTest::newRow(qPrintable(codec)) << codec;
    }

    void softwarePresetOptions_data() {
        QTest::addColumn<int>("index");
        for (int index = 0; index < NUMBER_PRESETS; ++index) {
            if ((index >= CODEC_QSV_FIRST && index <= 15) || index == 29) continue;
            QTest::newRow(qPrintable(QString::number(index))) << index;
        }
    }

    void softwarePresetOptions() {
        QFETCH(int, index);
        Tables tables;
        auto job = videoJob({}, tables.arr_params[index].video.codec);
        job.video = tables.arr_params[index].video;
        job.muxOptions = tables.arr_params[index].muxOptions;
        job.metadata = tables.arr_params[index].metadata;
        job.format = "null";
        if (!avcodec_find_encoder_by_name(job.video.codec.toUtf8().constData())) QSKIP("Encoder not available");
        job.duration = 0.12;
        if (index >= 22 && index <= 26) job.video.filter = "scale=256:128";
        if (job.video.codec == "libx265") {
            job.video.options["preset"] = "ultrafast";
            job.video.options["x265-params"] = "pools=1:frame-threads=1";
        }
        if (job.video.codec == "libsvtav1") {
            job.video.options["preset"] = "12";
            job.video.options["svtav1-params"] = "lp=2";
        }
        QVERIFY2(execute(job), qPrintable(lastError));
    }

    void twoPass() {
        QFETCH(QString, codec);
        const QString output = directory.filePath(codec + ".mkv");
        auto job = videoJob({}, codec);
        job.video.options["b"] = "200000";
        job.format = "null";
        job.duration = 1;
        job.passLogPrefix = directory.filePath(codec + "-stats");
        job.video.pass = Pass::First;
        if (codec == "libx264") job.video.options["preset"] = "ultrafast";
        if (codec == "libx265") {
            job.video.options["preset"] = "ultrafast";
            job.video.options["x265-params"] = "pools=1:frame-threads=1";
        }
        if (codec == "libvpx-vp9") job.video.options["speed"] = "4";
        QVERIFY2(execute(job), qPrintable(lastError));
        job.format.clear();
        job.output = output;
        job.video.pass = Pass::Second;
        QVERIFY2(execute(job), qPrintable(lastError));
        QCOMPARE(frames(output), 25);
    }

    void thumbnails() {
        const QString image = directory.filePath("preview.png");
        QString error;
        QVERIFY2(FFmpegWorker::thumbnail(combined, image, 0.6, 144, false, &error), qPrintable(error));
        const QImage decoded(image);
        QCOMPARE(decoded.size(), QSize(144, 81));
        QVERIFY2(FFmpegWorker::thumbnail(combined, image, 10, 480, true, &error), qPrintable(error));
        QVERIFY(!QImage(image).isNull());
        QVERIFY(!FFmpegWorker::thumbnail(audio, image, 0, 144, false, &error));
    }

    void applicationEncoders_data() {
        QTest::addColumn<int>("codec");
        QTest::addColumn<int>("passes");
        QTest::newRow("H264") << 3 << 0;
        QTest::newRow("H264 two passes") << 3 << 1;
        QTest::newRow("H265 HDR metadata") << 1 << 0;
        QTest::newRow("H265 HDR two passes") << 1 << 1;
        if (qgetenv("CINE_TEST_NVENC") == "1") {
            QTest::newRow("NVENC HEVC 10 bit HDR") << 13 << 0;
            QTest::newRow("NVENC HEVC 8 bit") << 14 << 0;
            QTest::newRow("NVENC H264") << 15 << 0;
        }
    }

    void applicationEncoders() {
        QFETCH(int, codec);
        QFETCH(int, passes);
        const auto preset = Tables().arr_params[codec];
        const bool hdr = preset.hdr;
        if (!avcodec_find_encoder_by_name(preset.video.codec.toUtf8().constData())) QSKIP("Encoder not available");
        if (hdr && QStandardPaths::findExecutable("mkvpropedit").isEmpty()) QSKIP("MKVToolNix not installed");
        Encoder encoder;
        QSignalSpy done(&encoder, &Encoder::onEncodingCompleted);
        QSignalSpy failed(&encoder, &Encoder::onEncodingError);
        QSignalSpy initFailed(&encoder, &Encoder::onEncodingInitError);
        QVector<QString> params(PARAMETERS_COUNT, "0");
        params[CurParamIndex::CODEC] = QString::number(codec);
        params[CurParamIndex::MODE] = "1"; // ABR
        params[CurParamIndex::BQR] = "0.2";
        params[CurParamIndex::PRESET] = "1"; // ultrafast
        params[CurParamIndex::PASS] = QString::number(passes);
        params[CurParamIndex::MIN_LUM] = hdr ? "0.005" : "";
        params[CurParamIndex::MAX_LUM] = hdr ? "1000" : "";
        params[CurParamIndex::MAX_CLL] = hdr ? "1000" : "";
        params[CurParamIndex::MAX_FALL] = hdr ? "400" : "";
        params[CurParamIndex::MASTER_DISPLAY] = hdr ? "3" : "0";
        Data data;
        data.videoMetadata.resize(6);
        const QString title = QString::fromUtf8("Фильм = \"test\"; A B");
        data.videoMetadata[VIDEO_MOVIENAME] = title;
        data.checks[Data::externAudioChecks] = {true};
        data.checks[Data::externAudioDef] = {true};
        data.fields[Data::externAudioPath] = {audio};
        data.fields[Data::externAudioLangs] = {"eng"};
        data.fields[Data::externAudioTitles] = {title};
        data.fields[Data::externAudioDuration] = {"2000"};
        data.checks[Data::externSubtChecks] = {true};
        data.fields[Data::externSubtPath] = {subtitles};
        data.fields[Data::externSubtLangs] = {"rus"};
        data.fields[Data::externSubtTitles] = {"Subtitles with spaces"};
        QString metadata[11];
        if (hdr) {
            metadata[CUR_COLOR_PRIMARY] = "BT2020";
            metadata[CUR_TRANSFER] = "PQ";
            metadata[CUR_COLOR_MATRIX] = "BT2020nc";
        }
        int frameCount = 0;
        const QString output = directory.filePath(QString("application-%1-%2.mkv").arg(codec).arg(passes));
        encoder.initEncoding(directory.filePath("hdr-temp.mkv"), video, output, "160", "90", "25",
                             0, 1, 2, "mkv", "", params, metadata, data, &frameCount, 0);
        QVERIFY(initFailed.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 30000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QCOMPARE(done.size(), 1);
        QCOMPARE(encoder.getEncodingState(), EncodingState::NotRunning);
        QCOMPARE(frames(output), 25);
        Media media(output);
        QCOMPARE(media.context->nb_streams, 3u);
        const auto *global = av_dict_get(media.context->metadata, "title", nullptr, 0);
        const auto *audioTitle = av_dict_get(media.context->streams[1]->metadata, "title", nullptr, 0);
        const auto *subTitle = av_dict_get(media.context->streams[2]->metadata, "title", nullptr, 0);
        QVERIFY(global && audioTitle && subTitle);
        QCOMPARE(QString::fromUtf8(global->value), title);
        QCOMPARE(QString::fromUtf8(audioTitle->value), title);
        QCOMPARE(QByteArray(subTitle->value), QByteArray("Subtitles with spaces"));
        QVERIFY(media.context->streams[1]->disposition & AV_DISPOSITION_DEFAULT);
        QCOMPARE(media.context->streams[2]->codecpar->codec_id, AV_CODEC_ID_ASS);
        if (hdr) {
            const auto *parameters = media.context->streams[0]->codecpar;
            QCOMPARE(parameters->color_primaries, AVCOL_PRI_BT2020);
            QCOMPARE(parameters->color_trc, AVCOL_TRC_SMPTE2084);
#if LIBAVCODEC_VERSION_MAJOR >= 61
            const auto *side = av_packet_side_data_get(parameters->coded_side_data, parameters->nb_coded_side_data,
                                                       AV_PKT_DATA_MASTERING_DISPLAY_METADATA);
            QVERIFY(side);
            const auto *display = reinterpret_cast<const AVMasteringDisplayMetadata *>(side->data);
            QCOMPARE(av_q2d(display->max_luminance), 1000.0);
#endif
        }
        EncoderStream track;
        StreamData source;
        source.input_file = audio;
        source.output_file = directory.filePath("track.wav");
        source.duration = 2;
        source.stream = 0;
        EncoderAudioParam audioParams{1, 3, 6, 1, "m4a"};
        EncoderSubtParam subtitleParams{1, "srt"};
        QSignalSpy trackDone(&track, &EncoderStream::onEncodingCompleted);
        QSignalSpy trackError(&track, &EncoderStream::onEncodingError);
        track.initEncoding(&source, &audioParams, &subtitleParams);
        QTRY_VERIFY_WITH_TIMEOUT(!trackDone.isEmpty() || !trackError.isEmpty(), 10000);
        QVERIFY2(trackError.isEmpty(), trackError.isEmpty() ? "" : qPrintable(trackError.first().first().toString()));
        QCOMPARE(track.getEncodingState(), EncodingState::NotRunning);
    }

    void codecErrorsIncludeLibraryDiagnostics() {
        FFmpegWorker worker;
        auto job = videoJob(directory.filePath("diagnostics.mkv"), "mpeg4");
        job.video.options["b"] = "invalid-bitrate-diagnostic";
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        QVERIFY2(worker.errorString().contains("invalid-bitrate-diagnostic"), qPrintable(worker.errorString()));
        QVERIFY(!QFile::exists(job.output));

        // A subsequent job must not inherit library errors from this attempt.
        job.video.options["b"] = "200000";
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Success);
        QVERIFY(worker.errorString().isEmpty());
        job.video.codec = "missing_encoder";
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        QVERIFY(!worker.errorString().contains("invalid-bitrate-diagnostic"));
    }

    void errorsAndInputProtection() {
        FFmpegWorker worker;
        auto job = videoJob(directory.filePath("error.mkv"), "missing_encoder");
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        QVERIFY(worker.errorString().contains("missing_encoder"));
        QVERIFY(!QFile::exists(job.output));
        job.video = StreamOptions();
        job.output = video;
        const qint64 originalSize = QFileInfo(video).size();
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        QCOMPARE(QFileInfo(video).size(), originalSize);
        job.output = directory.filePath("invalid.mkv");
        job.inputs[0].path = directory.filePath("missing.mkv");
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        job.inputs[0].path = video;
        job.streams[0].input = 1;
        QVERIFY_EXCEPTION_THROWN(job.validate(), std::runtime_error);
        worker.startJob(job); QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Failed);
        QVERIFY(worker.errorString().contains("stream selection"));
        QVERIFY(!QFile::exists(job.output));
        job.streams[0].input = 0;
        job.video.pass = Pass::First;
        QVERIFY_EXCEPTION_THROWN(job.validate(), std::runtime_error);
        job.video.pass = Pass::Single;
        job.streams.clear();
        QVERIFY_EXCEPTION_THROWN(job.validate(), std::runtime_error);
    }

    void pauseResumeCancelAndReuse() {
        FFmpegWorker worker;
        QSemaphore paused;
        std::atomic<bool> pauseOnProgress{true};
        connect(&worker, &FFmpegWorker::progress, &worker, [&](int percent, float) {
            if (percent < 100 && pauseOnProgress.exchange(false)) { worker.pause(); paused.release(); }
        }, Qt::DirectConnection);
        auto job = videoJob(directory.filePath("cancelled.mkv"), "mpeg4");
        worker.startJob(job);
        QVERIFY(paused.tryAcquire(1, 5000));
        QVERIFY(!worker.wait(50));
        worker.cancel();
        QVERIFY(worker.wait(5000));
        QCOMPARE(worker.result(), FFmpegWorker::Cancelled);
        pauseOnProgress = true;
        worker.startJob(job);
        QVERIFY(paused.tryAcquire(1, 5000));
        worker.resume();
        QVERIFY(worker.wait(5000));
        QVERIFY2(worker.result() == FFmpegWorker::Success, qPrintable(worker.errorString()));
        QCOMPARE(frames(job.output), 50);
    }
};

QTEST_GUILESS_MAIN(FFmpegIntegration)
#include "ffmpeg_integration.moc"
