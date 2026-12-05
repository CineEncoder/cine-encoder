/***********************************************************************

                          C I N E   E N C O D E R
                                JULY, 2020
                            COPYRIGHT (C) 2020

 FILE: encoder.cpp
 COMMENT:
 LICENSE: GNU General Public License v3.0

***********************************************************************/

#include "encoder.h"
#include "tables.h"
#include <QDir>
#include <QMap>
#include <iostream>
#include <math.h>
#include <QDateTime>
#include <algorithm>


#define rnd(num) static_cast<int>(round(num))


Encoder::Encoder(QObject *parent) :
    QObject(parent)
{
    m_metadataProcess = new QProcess(this);
    m_metadataProcess->setProcessChannelMode(QProcess::MergedChannels);
    m_worker = new FFmpegWorker(this);
    connect(m_worker, &FFmpegWorker::progress, this, &Encoder::onEncodingProgress);
    connect(m_worker, &FFmpegWorker::log, this, &Encoder::onEncodingLog);
    connect(m_worker, &QThread::finished, this, [this]() {
        m_worker->wait();
        if (m_stopping || m_worker->result() == FFmpegWorker::Cancelled) {
            abort();
        } else {
            _error_message = m_worker->errorString();
            completed(m_worker->result() == FFmpegWorker::Success ? 0 : 1);
        }
    });
}

Encoder::~Encoder()
{
    m_worker->disconnect(this);
    m_worker->cancel();
    m_worker->wait();
    m_metadataProcess->disconnect(this);
    if (m_metadataProcess->state() != QProcess::NotRunning) {
        m_metadataProcess->kill();
        m_metadataProcess->waitForFinished();
    }
}

/************************************************
** Encoder
************************************************/

void Encoder::initEncoding(const QString  &temp_file,
                           const QString  &input_file,
                           const QString  &output_file,
                           const QString  &_width,
                           const QString  &_height,
                           const QString  &_fps,
                           const double   &_startTime,
                           const double   &_endTime,
                           const double   &_dur,
                           const QString  &container,
                           QString  globalTitle,
                           QVector<QString> _cur_param,
                           const QString  (&_hdr)[11],
                           Data           data,
                           int            *_fr_count,
                           int            streamCutting)
{
    if (m_active) return;
    m_passDirectory.reset(new QTemporaryDir);
    if (!m_passDirectory->isValid()) {
        emit onEncodingInitError(tr("Cannot create a temporary directory for encoding statistics."));
        return;
    }
    m_stopping = false;
    m_paused = false;
    Print("Make preset...");
    Tables t;
    _temp_file = temp_file;
    int *fr_count = _fr_count;
    int _CODEC = _cur_param[CurParamIndex::CODEC].toInt();
    int _MODE = _cur_param[CurParamIndex::MODE].toInt();
    //int _CONTAINER = _cur_param[CurParamIndex::CONTAINER].toInt();
    QString _BQR = _cur_param[CurParamIndex::BQR];
    QString _MINRATE = _cur_param[CurParamIndex::MINRATE];
    QString _MAXRATE = _cur_param[CurParamIndex::MAXRATE];
    QString _BUFSIZE = _cur_param[CurParamIndex::BUFSIZE];
    int _LEVEL = _cur_param[CurParamIndex::LEVEL].toInt();
    int _FRAME_RATE = _cur_param[CurParamIndex::FRAME_RATE].toInt();
    int _BLENDING = _cur_param[CurParamIndex::BLENDING].toInt();
    int _WIDTH = _cur_param[CurParamIndex::WIDTH].toInt();
    int _HEIGHT = _cur_param[CurParamIndex::HEIGHT].toInt();
    int _PASS = _cur_param[CurParamIndex::PASS].toInt();
    int _PRESET = _cur_param[CurParamIndex::PRESET].toInt();
    int _COLOR_RANGE = _cur_param[CurParamIndex::COLOR_RANGE].toInt();
    int _MATRIX = _cur_param[CurParamIndex::MATRIX].toInt();
    int _PRIMARY = _cur_param[CurParamIndex::PRIMARY].toInt();
    int _TRC = _cur_param[CurParamIndex::TRC].toInt();
    QString _MIN_LUM = _cur_param[CurParamIndex::MIN_LUM].replace(",", ".");
    QString _MAX_LUM = _cur_param[CurParamIndex::MAX_LUM].replace(",", ".");
    QString _MAX_CLL = _cur_param[CurParamIndex::MAX_CLL].replace(",", ".");
    QString _MAX_FALL = _cur_param[CurParamIndex::MAX_FALL].replace(",", ".");
    int _MASTER_DISPLAY = _cur_param[CurParamIndex::MASTER_DISPLAY].toInt();
    QString _CHROMA_COORD = _cur_param[CurParamIndex::CHROMA_COORD];
    QString _WHITE_COORD = _cur_param[CurParamIndex::WHITE_COORD];
    int _AUDIO_CODEC = _cur_param[CurParamIndex::AUDIO_CODEC].toInt();
    int _AUDIO_BITRATE = _cur_param[CurParamIndex::AUDIO_BITRATE].toInt();
    int _AUDIO_SAMPLING = _cur_param[CurParamIndex::ASAMPLE_RATE].toInt();
    int _AUDIO_CHANNELS = _cur_param[CurParamIndex::ACHANNELS].toInt();
    int _REP_PRIM = _cur_param[CurParamIndex::REP_PRIM].toInt();
    int _REP_MATRIX = _cur_param[CurParamIndex::REP_MATRIX].toInt();
    int _REP_TRC = _cur_param[CurParamIndex::REP_TRC].toInt();

    m_job = FFmpegJob();
    m_muxJob = FFmpegJob();
    m_metadataArguments.clear();
    _error_message.clear();
    _flag_two_pass = false;
    _flag_hdr = t.arr_params[_CODEC].hdr;
    _mux_mode = false;
    *fr_count = 0;

    const auto &codec = t.arr_params[_CODEC];
    m_job.video = codec.video;
    m_job.muxOptions = codec.muxOptions;
    m_job.metadata = codec.metadata;
    if (codec.creationTime)
        m_job.metadata["creation_time"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m_job.copyMetadata = false;
    m_job.copyChapters = false;
    m_job.inputs.append(FFmpegJob::Input(input_file, 0, {{"probesize", "100M"}, {"analyzeduration", "50M"}}));
    m_job.streams.append(FFmpegJob::StreamMapping(0, FFmpegJob::MediaType::Video, 0, true));
    m_job.output = _flag_hdr ? temp_file : output_file;
    m_job.passLogPrefix = m_passDirectory->path() + "/pass";

    m_muxJob.inputs.append(FFmpegJob::Input(temp_file));
    m_muxJob.output = output_file;
    m_muxJob.streams = {{0, FFmpegJob::MediaType::Video, 0, true},
                        {0, FFmpegJob::MediaType::Audio, -1, true}};
    m_muxJob.muxOptions["movflags"] = "+write_colr";

    /****************************************** Resize ****************************************/
    QString resize_vf = "";
    const QString new_width = (t.arr_width[_WIDTH] != "Source") ? t.arr_width[_WIDTH] : _width;
    const QString new_height = (t.arr_height[_HEIGHT] != "Source") ? t.arr_height[_HEIGHT] : _height;
    if ((t.arr_width[_WIDTH] != "Source") || (t.arr_height[_HEIGHT] != "Source")) {
        resize_vf = QString("scale=%1:%2,setsar=1:1").arg(new_width, new_height);
    }

    /******************************************* FPS *****************************************/

    QString fps_vf = "";
    double fps_dest;

    if (t.frame_rate[_FRAME_RATE] != "Source") {
        fps_dest = t.frame_rate[_FRAME_RATE].toDouble();
        if (_BLENDING == t.Blending::Simple) {
            fps_vf = QString("fps=fps=%1").arg(t.frame_rate[_FRAME_RATE]);
        }
        else
        if (_BLENDING == t.Blending::Interpolated)
            fps_vf = QString("framerate=fps=%1").arg(t.frame_rate[_FRAME_RATE]);
        else
        if (_BLENDING == t.Blending::MCI)
            fps_vf = QString("minterpolate=fps=%1:mi_mode=mci:mc_mode=aobmc:me_mode=bidir:vsbmc=1")
                    .arg(t.frame_rate[_FRAME_RATE]);
        else
        if (_BLENDING == t.Blending::Blend)
            fps_vf = QString("minterpolate=fps=%1:mi_mode=blend").arg(t.frame_rate[_FRAME_RATE]);
    } else
        fps_dest = _fps.toDouble();

    /****************************************** Split ****************************************/

    QVector<double> extDurVect;
    foreach (auto dur, FIELDS(externAudioDuration))
        extDurVect.push_back(0.001*dur.toDouble());
    double minExtTime = extDurVect.isEmpty() ? 0 : *std::min_element(std::begin(extDurVect), std::end(extDurVect));
    Print("Min external time: " << minExtTime);

    double duration = _endTime - _startTime;
    if (streamCutting == 1) {
        if (minExtTime > 0) {
            if (minExtTime < duration || minExtTime < _dur)
                duration = minExtTime;
            else
            if (_dur < minExtTime)
                duration = _dur;
        }
    }
    Print("Cut duration: " << duration);
    m_job.duration = duration > 0 ? duration : _dur;
    *fr_count = rnd(m_job.duration * fps_dest);
    if (*fr_count <= 0) {
        emit onEncodingInitError(tr("The file does not contain FPS information!\nSelect the correct input file!"));
        return;
    }
    if (duration > 0) {
        m_job.inputs[0].start = _startTime;
        m_job.maxVideoFrames = *fr_count;
    }
    m_muxJob.duration = m_job.duration;

    /************************************** Metadata and streams ******************************/

    m_job.streams[0].metadata["title"] = globalTitle.isEmpty()
        ? data.videoMetadata.value(VIDEO_TITLE) : globalTitle;
    const QPair<const char *, int> fields[] = {
        {"title", VIDEO_MOVIENAME}, {"author", VIDEO_AUTHOR}, {"description", VIDEO_DESCRIPTION},
        {"year", VIDEO_YEAR}, {"author", VIDEO_PERFORMER}
    };
    for (const auto &field : fields)
        if (!data.videoMetadata.value(field.second).isEmpty())
            m_job.metadata[field.first] = data.videoMetadata[field.second];

    auto addTrack = [this](int input, FFmpegJob::MediaType type, int ordinal,
                          const QString &language, const QString &title, bool isDefault) {
        FFmpegJob::StreamMapping track(input, type, ordinal, true);
        track.metadata = {{"language", language}, {"title", title}};
        track.disposition = isDefault ? 1 : 0;
        m_job.streams.append(track);
    };
    Q_LOOP(k, 0, CHECKS(audioChecks).size()) {
        if (CHECKS(audioChecks)[k])
            addTrack(0, FFmpegJob::MediaType::Audio, k,
                     FIELDS(audioLangs).value(k), FIELDS(audioTitles).value(k), CHECKS(audioDef).value(k));
    }
    Q_LOOP(k, 0, CHECKS(externAudioChecks).size()) {
        if (CHECKS(externAudioChecks)[k]) {
            const int input = m_job.inputs.size();
            m_job.inputs.append(FFmpegJob::Input(FIELDS(externAudioPath).value(k)));
            addTrack(input, FFmpegJob::MediaType::Audio, -1, FIELDS(externAudioLangs).value(k),
                     FIELDS(externAudioTitles).value(k), CHECKS(externAudioDef).value(k));
        }
    }
    Q_LOOP(k, 0, CHECKS(subtChecks).size()) {
        if (CHECKS(subtChecks)[k])
            addTrack(0, FFmpegJob::MediaType::Subtitle, k,
                     FIELDS(subtLangs).value(k), FIELDS(subtTitles).value(k), CHECKS(subtDef).value(k));
    }
    Q_LOOP(k, 0, CHECKS(externSubtChecks).size()) {
        if (CHECKS(externSubtChecks)[k]) {
            const int input = m_job.inputs.size();
            m_job.inputs.append(FFmpegJob::Input(FIELDS(externSubtPath).value(k)));
            addTrack(input, FFmpegJob::MediaType::Subtitle, -1, FIELDS(externSubtLangs).value(k),
                     FIELDS(externSubtTitles).value(k), CHECKS(externSubtDef).value(k));
        }
    }

    /************************************* Level module **************************************/

    auto &videoOptions = m_job.video.options;
    const QString selected_level = t.arr_level[_CODEC][_LEVEL];
    if (!selected_level.isEmpty() && selected_level != tr("Auto"))
        videoOptions["level"] = selected_level;

    /************************************* Rate control ***************************************/

    const QString bitrate = QString::number(1000000.0 * _BQR.toDouble(), 'f', 0);
    const QString minrate = QString::number(1000000.0 * _MINRATE.toDouble(), 'f', 0);
    const QString maxrate = QString::number(1000000.0 * _MAXRATE.toDouble(), 'f', 0);
    const QString bufsize = QString::number(1000000.0 * _BUFSIZE.toDouble(), 'f', 0);
    const QString selected_mode = t.arr_mode[_CODEC][_MODE];
    if (selected_mode == "CBR" || selected_mode == "ABR" || selected_mode == "VBR" || selected_mode == "VBR_NV")
        videoOptions["b"] = bitrate;
    if (selected_mode == "CBR" || selected_mode == "VBR" || selected_mode == "VBR_NV") {
        videoOptions["minrate"] = selected_mode == "CBR" ? bitrate : minrate;
        videoOptions["maxrate"] = selected_mode == "CBR" ? bitrate : maxrate;
        videoOptions["bufsize"] = bufsize;
    }
    if (selected_mode == "VBR_NV") videoOptions["rc"] = "vbr";
    if (selected_mode == "CRF") videoOptions["crf"] = _BQR;
    if (selected_mode == "CQP") {
        videoOptions["b"] = "0";
        videoOptions["cq"] = videoOptions["qmin"] = videoOptions["qmax"] = _BQR;
    }
    if (selected_mode == "CQP_QS") {
        videoOptions["global_quality"] = _BQR;
        videoOptions["look_ahead"] = "1";
    }
    if (selected_mode == "CQP_VA") {
        videoOptions["qp"] = _BQR;
        videoOptions["rc_mode"] = "4";
    }
    const QString selected_preset = t.getCurrentPreset(_CODEC, _PRESET);
    if (!selected_preset.isEmpty() && selected_preset != tr("None"))
        videoOptions["preset"] = selected_preset.toLower();

    const QString selected_pass = t.arr_pass[_CODEC][_PASS];
    _flag_two_pass = selected_pass == tr("2 Pass_x265") || selected_pass == tr("2 Pass");
    if (_flag_two_pass) m_job.video.pass = FFmpegJob::Pass::Second;
    if (selected_pass == tr("2 Pass Optimisation")) videoOptions["multipass"] = "fullres";

    m_job.audio = t.audioSettings(t.arr_acodec[_CODEC][_AUDIO_CODEC], _AUDIO_BITRATE,
                                 _AUDIO_SAMPLING, _AUDIO_CHANNELS);
    QString subtitleCodec;
    if (container == "mkv") subtitleCodec = "ass";
    else if (container == "webm") subtitleCodec = "webvtt";
    else if (container == "mp4" || container == "mov") subtitleCodec = "mov_text";
    else emit onEncodingError(tr("Container '%1' will be transcoded without subtitles.").arg(container), true);
    if (!subtitleCodec.isEmpty()) {
        m_muxJob.subtitle = FFmpegJob::StreamOptions(subtitleCodec);
        m_muxJob.streams.append(FFmpegJob::StreamMapping(0, FFmpegJob::MediaType::Subtitle, -1, true));
    }
    if (_flag_hdr) m_job.subtitle = FFmpegJob::StreamOptions("ass");
    else if (!subtitleCodec.isEmpty()) m_job.subtitle = FFmpegJob::StreamOptions(subtitleCodec);
    else {
        auto &streams = m_job.streams;
        streams.erase(std::remove_if(streams.begin(), streams.end(), [](const FFmpegJob::StreamMapping &stream) {
            return stream.type == FFmpegJob::MediaType::Subtitle;
        }), streams.end());
    }

    /************************************* Color module ***************************************/

    // color primaries

    const QString arr_colorprim[11] = {
        "Source",    "bt470m",   "bt470bg",  "bt709",    "bt2020", "smpte170m",
        "smpte240m", "smpte428", "smpte431", "smpte432", "film"
    };
    const QMap<QString, QString> curr_colorprim = {
        {"BT709",           "bt709"},
        {"BT2020",          "bt2020"},
        {"BT601 NTSC",      "smpte170m"},
        {"BT601 PAL",       "bt470bg"},
        {"BT470 System M",  "bt470m"},
        {"SMPTE 240M",      "smpte240m"},
        {"Generic film",    "film"},
        {"DCI P3",          "smpte431"},
        {"XYZ",             "smpte428"},
        {"Display P3",      "smpte432"},
        {"",                ""}
    };

    QString colorprim_vf = "";
    const QString selected_colorprim = arr_colorprim[_PRIMARY];
    if (!curr_colorprim.contains(_hdr[CUR_COLOR_PRIMARY])) {
        _message = tr("Can\'t find color primaries %1 in source map.").arg(_hdr[CUR_COLOR_PRIMARY]);
        emit onEncodingInitError(_message);
        return;
    }
    if (selected_colorprim == "Source") {
        if (_hdr[CUR_COLOR_PRIMARY] != "") {
            videoOptions["color_primaries"] = curr_colorprim[_hdr[CUR_COLOR_PRIMARY]];
        }
    }
    else {
        videoOptions["color_primaries"] = selected_colorprim;
        if (_REP_PRIM == 2) {
            colorprim_vf = QString("zscale=p=%1").arg(selected_colorprim);
        }
    }

    // color matrix

    const QString arr_colormatrix[14] = {
        "Source", "bt470bg", "bt709", "bt2020nc", "bt2020c", "smpte170m", "smpte240m",
        "smpte2085", "chroma-derived-nc", "chroma-derived-c", "fcc", "GBR", "ICtCp", "YCgCo"
    };
    const QMap<QString, QString> curr_colormatrix = {
        {"BT709",                   "bt709"},
        {"BT2020nc",                "bt2020nc"},
        {"BT2020c",                 "bt2020c"},
        {"FCC73682",                "fcc"},
        {"BT470SystemB/G",          "bt470bg"},
        {"SMPTE240M",               "smpte240m"},
        {"YCgCo",                   "YCgCo"},
        {"Y'D'zD'x",                "smpte2085"},
        {"Chromaticity-derivednc",  "chroma-derived-nc"},
        {"Chromaticity-derivedc",   "chroma-derived-c"},
        {"ICtCp",                   "ICtCp"},
        {"BT601",                   "smpte170m"},
        {"Identity",                "GBR"},
        {"",                        ""}
    };

    QString colormatrix_vf = "";
    const QString selected_colormatrix = arr_colormatrix[_MATRIX];
    if (!curr_colormatrix.contains(_hdr[CUR_COLOR_MATRIX])) {
        _message = tr("Can\'t find color matrix %1 in source map.").arg(_hdr[CUR_COLOR_MATRIX]);
        emit onEncodingInitError(_message);
        return;
    }
    if (selected_colormatrix == "Source") {
        if (_hdr[CUR_COLOR_MATRIX] != "") {
            videoOptions["colorspace"] = curr_colormatrix[_hdr[CUR_COLOR_MATRIX]];
        }
    }
    else {
        videoOptions["colorspace"] = selected_colormatrix;
        if (_REP_MATRIX == 2) {
            colormatrix_vf = QString("zscale=m=%1").arg(selected_colormatrix);
        }
    }

    // transfer characteristics

    const QString arr_trc[17] = {
        "Source", "bt470m", "bt470bg", "bt709", "bt1361e", "bt2020-10", "bt2020-12", "smpte170m",
        "smpte240m", "smpte428", "smpte2084", "arib-std-b67", "linear", "log100", "log316",
        "iec61966-2-1", "iec61966-2-4"
    };
    const QMap<QString, QString> curr_transfer = {
        {"BT709",                    "bt709"},
        {"PQ",                       "smpte2084"},
        {"HLG",                      "arib-std-b67"},
        {"BT2020 (10-bit)",          "bt2020-10"},
        {"BT2020 (12-bit)",          "bt2020-12"},
        {"BT470 System M",           "bt470m"},
        {"BT470 System B/G",         "bt470bg"},
        {"SMPTE 240M",               "smpte240m"},
        {"Linear",                   "linear"},
        {"Logarithmic (100:1)",      "log100"},
        {"Logarithmic (31622777:1)", "log316"},
        {"xvYCC",                    "iec61966-2-4"},
        {"BT1361",                   "bt1361e"},
        {"sRGB/sYCC",                "iec61966-2-1"},
        {"SMPTE 428M",               "smpte428"},
        {"BT601",                    "smpte170m"},
        {"",                         ""}
    };

    QString transfer_vf = "";
    const QString selected_transfer = arr_trc[_TRC];
    if (!curr_transfer.contains(_hdr[CUR_TRANSFER])) {
        _message = tr("Can\'t find transfer characteristics %1 in source map.").arg(_hdr[CUR_TRANSFER]);
        emit onEncodingInitError(_message);
        return;
    }
    if (selected_transfer == "Source") {
        if (_hdr[CUR_TRANSFER] != "") {
            videoOptions["color_trc"] = curr_transfer[_hdr[CUR_TRANSFER]];
        }
    }
    else {
        videoOptions["color_trc"] = selected_transfer;
        if (_REP_TRC == 2) {
            transfer_vf = QString("zscale=t=%1").arg(selected_transfer);
        }
    }

    QStringList filters;
    for (const QString &filter : {fps_vf, resize_vf, colorprim_vf, colormatrix_vf, transfer_vf})
        if (!filter.isEmpty()) filters.append(filter);
    m_job.video.filter = filters.join(',');

    /************************************* HDR metadata ***************************************/

    if (_flag_hdr) {
        if (_COLOR_RANGE == 1 || (_COLOR_RANGE == 0 && _hdr[CUR_COLOR_RANGE] == "Full"))
            videoOptions["color_range"] = "pc";
        else if (_COLOR_RANGE == 2 || (_COLOR_RANGE == 0 && _hdr[CUR_COLOR_RANGE] == "Limited"))
            videoOptions["color_range"] = "tv";

        // MKVToolNix is an external tool: keep its arguments as separate values.
        auto editProperty = [this](const QString &name, const QString &value) {
            if (value.isEmpty()) m_metadataArguments << "-d" << name;
            else m_metadataArguments << "-s" << name + '=' + value;
        };
        editProperty("max-luminance", _MAX_LUM.isEmpty() ? _hdr[CUR_MAX_LUM] : _MAX_LUM);
        editProperty("min-luminance", _MIN_LUM.isEmpty() ? _hdr[CUR_MIN_LUM] : _MIN_LUM);
        editProperty("max-content-light", _MAX_CLL.isEmpty() ? _hdr[CUR_MAX_CLL] : _MAX_CLL);
        editProperty("max-frame-light", _MAX_FALL.isEmpty() ? _hdr[CUR_MAX_FALL] : _MAX_FALL);

        /************************************* Display module ***************************************/

        enum Display {Display_P3, Dci_P3, Bt_2020, Bt_709};
        enum Coord {red_x, red_y, green_x, green_y, blue_x, blue_y, white_x, white_y};
        const QString arr_coord[4][8] = {
            {"0.680", "0.320", "0.265", "0.690", "0.150", "0.060", "0.3127", "0.3290"}, // Display_P3
            {"0.680", "0.320", "0.265", "0.690", "0.150", "0.060", "0.314",  "0.3510"}, // DCI_P3
            {"0.708", "0.292", "0.170", "0.797", "0.131", "0.046", "0.3127", "0.3290"}, // BT.2020
            {"0.640", "0.330", "0.30",  "0.60",  "0.150", "0.060", "0.3127", "0.3290"}  // BT.709
        };
        QString current_coord[8] = {"", "", "", "", "", "", "", ""};

        auto fill_coord = [&current_coord, &arr_coord](int display){
            for (int i = red_x; i <= white_y; i++) {
                current_coord[i] = arr_coord[display][i];
            }
        };
        if (_MASTER_DISPLAY == MasterDisplay::SOURCE) {     // From source
            if (_hdr[CUR_MASTER_DISPLAY] == "Display P3") {
                fill_coord(Display::Display_P3);
            } else
            if (_hdr[CUR_MASTER_DISPLAY] == "DCI P3") {
                fill_coord(Display::Dci_P3);
            } else
            if (_hdr[CUR_MASTER_DISPLAY] == "BT.2020") {
                fill_coord(Display::Bt_2020);
            } else
            if (_hdr[CUR_MASTER_DISPLAY] == "BT.709") {
                fill_coord(Display::Bt_709);
            } else
            if (_hdr[CUR_MASTER_DISPLAY] == "Undefined") {
                const QStringList chr = _hdr[CUR_CHROMA_COORD].split(",");
                if (chr.size() == 6) {
                    for (int i = red_x; i <= blue_y; i++) {
                        current_coord[i] = chr[i];
                    }
                } else {
                    _message = tr("Incorrect master display chroma coordinates source parameters!");
                    emit onEncodingInitError(_message);
                    return;
                }
                const QStringList wht = _hdr[CUR_WHITE_COORD].split(",");
                if (wht.size() == 2) {
                    current_coord[white_x] = wht[0];
                    current_coord[white_y] = wht[1];
                } else {
                    _message = tr("Incorrect master display white point coordinates source parameters!");
                    emit onEncodingInitError(_message);
                    return;
                }
            }
        }
        if (_MASTER_DISPLAY == MasterDisplay::DISPLAY_P3) {     // Display P3
            fill_coord(Display::Display_P3);
        } else
        if (_MASTER_DISPLAY == MasterDisplay::DCI_P3) {     // DCI P3
            fill_coord(Display::Dci_P3);
        } else
        if (_MASTER_DISPLAY == MasterDisplay::BT_2020) {     // BT.2020
            fill_coord(Display::Bt_2020);
        } else
        if (_MASTER_DISPLAY == MasterDisplay::BT_709) {     // BT.709
            fill_coord(Display::Bt_709);
        } else
        if (_MASTER_DISPLAY == MasterDisplay::CUSTOM) {     // Custom
            QStringList chr = _CHROMA_COORD.split(",");
            if (chr.size() == 6) {
                for (int i = red_x; i <= blue_y; i++) {
                    current_coord[i] = chr[i];
                }
            }
            QStringList wht = _WHITE_COORD.split(",");
            if (wht.size() == 2) {
                current_coord[white_x] = wht[0];
                current_coord[white_y] = wht[1];
            }
        }

        const QString coordinateProperties[] = {
            "chromaticity-coordinates-red-x", "chromaticity-coordinates-red-y",
            "chromaticity-coordinates-green-x", "chromaticity-coordinates-green-y",
            "chromaticity-coordinates-blue-x", "chromaticity-coordinates-blue-y",
            "white-coordinates-x", "white-coordinates-y"
        };
        for (int i = red_x; i <= white_y; ++i) editProperty(coordinateProperties[i], current_coord[i]);
    }
    encode();
}

void Encoder::encode()
{
    FFmpegJob job = _mux_mode ? m_muxJob : m_job;
    QString mode;
    if (_mux_mode) mode = tr("Muxing:");
    else if (_flag_two_pass) {
        mode = tr("1-st pass:");
        job.video.pass = FFmpegJob::Pass::First;
        job.format = "null";
        job.output.clear();
        job.inputs.resize(1);
        auto &streams = job.streams;
        streams.erase(std::remove_if(streams.begin(), streams.end(), [](const FFmpegJob::StreamMapping &stream) {
            return stream.type != FFmpegJob::MediaType::Video;
        }), streams.end());
    } else mode = tr("Encoding:");
    emit onEncodingMode(mode);
    emit onEncodingProgress(0, 0.0f);
    if (!_mux_mode) emit onEncodingStarted();
    try {
        m_active = true;
        m_worker->startJob(job, m_paused);
    } catch (const std::exception &error) {
        m_active = false;
        emit onEncodingError(QString::fromUtf8(error.what()));
    }
}

void Encoder::add_metadata() // Add metedata
{
    Print("Add metadata ...");
    _mux_mode = true;
    m_metadataProcess->disconnect();
    connect(m_metadataProcess, SIGNAL(readyReadStandardOutput()), this, SLOT(metadataLog()));
    connect(m_metadataProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        if (m_stopping) { abort(); return; }
        // MKVToolNix uses 1 for warnings and 2 for errors.
        if (status == QProcess::NormalExit && code <= 1) encode();
        else completed(code ? code : 1);
    });
    emit onEncodingMode(tr("Add data:"));
    emit onEncodingProgress(0, 0.0f);
    QStringList arguments;
    arguments << "--edit" << "track:1" << m_metadataArguments << _temp_file;
    m_metadataProcess->start("mkvpropedit", arguments);
    if (!m_metadataProcess->waitForStarted()) {
        Print("cmd command not found!!!");
        m_metadataProcess->disconnect();
        _message = tr("An unknown error occured!\n Possible mkvtoolnix not installed.\n");
        m_active = false;
        emit onEncodingError(_message);
    }
}

void Encoder::metadataLog()   // Progress mkvpropedit
{
    const QString line = QString(m_metadataProcess->readAllStandardOutput());
    emit onEncodingLog(line);
    _error_message = line;

}

EncodingState Encoder::getEncodingState()
{
    return m_active ? EncodingState::Running : EncodingState::NotRunning;
}

void Encoder::pauseEncoding() { m_paused = true; m_worker->pause(); }
void Encoder::resumeEncoding() { m_paused = false; m_worker->resume(); }

void Encoder::stopEncoding()
{
    if (!m_active) return;
    m_stopping = true;
    m_worker->cancel();
    if (m_metadataProcess->state() != QProcess::NotRunning) m_metadataProcess->kill();
}

void Encoder::killEncoding()
{
    stopEncoding();
    m_worker->wait();
    if (m_metadataProcess->state() != QProcess::NotRunning) m_metadataProcess->waitForFinished();
}

void Encoder::completed(int exit_code)
{
    m_metadataProcess->disconnect();
    if (exit_code == 0) {
        if (_mux_mode) {
            if (_flag_hdr)
                QDir().remove(_temp_file);
            emit onEncodingProgress(100, 0.0f);
            m_active = false;
            emit onEncodingCompleted();
        } else {
            if (!_flag_two_pass && _flag_hdr) {
                add_metadata();
            } else
            if (!_flag_two_pass && !_flag_hdr) {
                emit onEncodingProgress(100, 0.0f);
                m_active = false;
                emit onEncodingCompleted();
            } else
            if (_flag_two_pass) {
                _flag_two_pass = false;
                encode();
            }
        }
    } else {
        if (_flag_hdr)
            QDir().remove(_temp_file);
        m_active = false;
        emit onEncodingError(_error_message);
    }
}

void Encoder::abort()
{
    m_metadataProcess->disconnect();
    if (_flag_hdr)
        QDir().remove(_temp_file);
    m_active = false;
    emit onEncodingAborted();
}
