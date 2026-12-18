/*
 * Copyright (c) 2005-2018, BearWare.dk
 * 
 * Contact Information:
 *
 * Bjoern D. Rasmussen
 * Kirketoften 5
 * DK-8260 Viby J
 * Denmark
 * Email: contact@bearware.dk
 * Phone: +45 20 20 54 59
 * Web: http://www.bearware.dk
 *
 * This source code is part of the TeamTalk SDK owned by
 * BearWare.dk. Use of this file, or its compiled unit, requires a
 * TeamTalk SDK License Key issued by BearWare.dk.
 *
 * The TeamTalk SDK License Agreement along with its Terms and
 * Conditions are outlined in the file License.txt included with the
 * TeamTalk SDK distribution.
 *
 */

#ifndef STREAMPLAYERS_H
#define STREAMPLAYERS_H

#include "avstream/AudioResampler.h"
#include "avstream/SoundSystem.h"
#include "codec/MediaUtil.h"
#include "mystd/MyStd.h"
#include "teamtalk/Common.h"
#include "teamtalk/PacketHelper.h"
#include "teamtalk/PacketLayout.h"

#if defined(ENABLE_SPEEX)
#include "codec/SpeexDecoder.h"
#endif
#if defined(ENABLE_OPUS)
#include "codec/OpusDecoder.h"
#endif
#if defined(ENABLE_VPX)
#include "codec/VpxDecoder.h"
#endif


#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <vector>

constexpr auto STOPPED_TALKING_DELAY = 500; //msec
// How long to observe the playout buffer before deciding whether
// there is a standing excess of buffered audio which can be removed
constexpr auto CATCHUP_WINDOW_MSEC = 2000;
// Network jitter is estimated from the latest packet in each window
// during the last 30 seconds (15 windows). The third worst window is
// used so a single event (e.g. a Wi-Fi stall or a delay spike lasting
// up to 2 windows) does not count as jitter and its latency is removed
// completely, while recurring jitter is kept as reserve.
constexpr auto CATCHUP_JITTER_HISTORY_WINDOWS = 15;
constexpr auto CATCHUP_JITTER_RANK = 3;
constexpr auto CATCHUP_MAX_JITTER_RESERVE_MSEC = 500;

namespace teamtalk {

    struct EncFrame
    {
        std::vector<char> enc_frames;
        std::vector<uint16_t> enc_frame_sizes;
        uint32_t timestamp = 0;
        int stream_id = 0;

        EncFrame() = default;
        void Reset()
        {
            timestamp = 0;
            enc_frames.clear();
            enc_frame_sizes.clear();
            stream_id = 0;
        }
    };

    using useraudio_callback_t = std::function< void (int userid, StreamType stream_type, const media::AudioFrame& frm) >;

    class AudioPlayer
        : public soundsystem::StreamPlayer
    {
    public:
        AudioPlayer(int userid, StreamType stream_type, soundsystem::soundsystem_t sndsys,
                    useraudio_callback_t audio_cb, const AudioCodec& codec,
                    audio_resampler_t& resampler);
        ~AudioPlayer() override;

        int GetUserID() const { return m_userid; }

        //returns reassembled AudioPacket if 'new_audpkt' has fragments
        audiopacket_t QueuePacket(const AudioPacket& new_audpkt);

        bool StreamPlayerCb(const soundsystem::OutputStreamer& streamer,
                                    short* output_buffer, int n_samples) override;

        bool PlayBuffer(short* output_buffer, int n_samples);
        virtual bool DecodeFrame(const EncFrame& enc_frame,
                                 short* output_buffer, int n_samples) = 0;

        uint32_t GetLastPlaytime() const { return m_last_playback; }
        uint16_t GetPlayedPacketNo() const { return m_play_pkt_no; }
        uint32_t GetPlayedPacketTime() const { return m_played_packet_time; }
        int GetBufferedAudioMSec();

        bool IsTalking() const { return m_talking; }
        void SetStoppedTalkingDelay(uint32_t msec) { m_play_stopped_delay = msec; }

        void SetStereoMask(StereoMask stereo) { m_stereo = stereo; }
        void SetNoRecording(bool no_recording) { m_no_recording = no_recording; }
        bool IsRecordingAllowed() const { return !m_no_recording; }

        void SetAudioBufferSize(int msec);

        // Remove standing latency which builds up in the playout
        // buffer after network outages, see AudioCatchUp
        void SetCatchUpMode(AudioCatchUp mode);
        AudioCatchUp GetCatchUpMode() const { return m_catchup_mode; }
        // Buffered audio which should not be removed (e.g. fixed jitter delay)
        void SetCatchUpReserveMSec(int msec);

        int GetNumAudioPacketsRecv(bool reset);
        int GetNumAudioPacketsLost(bool reset);

        const AudioCodec& GetAudioCodec() const { return m_codec; }
        int GetStreamID() const { return m_stream_id; }

    protected:
        void CleanUpAudioFragments(uint16_t too_old_packet_no);
        void AddPacket(const AudioPacket& packet);
        virtual void Reset();

    private:
        bool DecodeNextPacket(short* output_buffer, int n_samples);
        void UpdateCatchUp();
        void SkipExcess();
        bool PlaySpeedUp(short* output_buffer, int n_samples);
        void CompressFifo(size_t newframe_offset);
        int GetFifoMSec() const;
        void ResetCatchUp();
        void CatchUpPacketArrived(uint16_t pkt_no, int stream_id);
        int GetJitterReserveMSec() const;

        int m_userid = 0;
        StreamType m_streamtype = STREAMTYPE_NONE;
        soundsystem::soundsystem_t m_sndsys;
        useraudio_callback_t m_audio_callback;
        bool m_talking = false;
        AudioCodec m_codec;
        //start/stop playback attributes
        uint32_t m_last_playback = 0;  //local timestamp for last playback
        uint32_t m_play_stopped_delay = STOPPED_TALKING_DELAY; //wait for how long to stop playing
        uint32_t m_played_packet_time = 0; //time of last packet to be send to audio buffer
        //AudioMuxer attributes
        uint32_t m_samples_played = 0;
        //Resample buffer
        audio_resampler_t m_resampler;
        std::vector<short> m_resample_buffer;
        StereoMask m_stereo = STEREO_BOTH;
        bool m_no_recording = false;
        //id of the stream currently being played
        int m_stream_id = 0;

        //stats
        int m_audiopackets_recv = 0;
        int m_audiopacket_lost = 0;

        //received frames
        using enc_frames_t = std::map<uint16_t, EncFrame, W16LessComp>;
        enc_frames_t m_buffer;
        int m_buffer_msec = 0;
        //current packet number being played
        uint16_t m_play_pkt_no = 0;

        //container for fragmented packets
        //packet no -> fragments
        using fragments_queue_t = std::map<uint16_t, audiofragments_t>;
        fragments_queue_t m_audfragments;
        std::recursive_mutex m_mutex;

        //catch-up of standing latency
        AudioCatchUp m_catchup_mode = AUDIOCATCHUP_NONE;
        int m_catchup_reserve_msec = 0;
        bool m_cu_window_active = false;
        uint32_t m_cu_window_start = 0;
        int m_cu_min_level_msec = 0;
        int m_cu_excess_samples = 0; //per channel
        bool m_cu_fadein = false;
        //packet arrival jitter
        int m_cu_arr_stream = 0;
        uint32_t m_cu_arr_t0 = 0;
        int64_t m_cu_arr_index = 0;
        uint16_t m_cu_arr_last_pkt = 0;
        uint32_t m_cu_arr_block_start = 0;
        int64_t m_cu_arr_block_min = 0;
        std::deque<int64_t> m_cu_arr_block_mins; //drift-tolerant reference
        std::deque<int> m_cu_jitter_hist;        //latest packet (msec) per window
        int m_cu_window_max_jitter = 0;
        std::vector<short> m_cu_fifo; //decoded, not yet played (interleaved)
    };

    using audio_player_t = std::shared_ptr< AudioPlayer >;

#if defined(ENABLE_SPEEX)
    class SpeexPlayer : public AudioPlayer
    {
    public:
        SpeexPlayer(int userid, StreamType stream_type, soundsystem::soundsystem_t sndsys,
                    useraudio_callback_t audio_cb, const AudioCodec& codec,
                    audio_resampler_t resampler);
        ~SpeexPlayer() override;

        bool DecodeFrame(const EncFrame& enc_frame,
                         short* output_buffer, int n_samples) override;

    protected:
        void Reset() override;
        SpeexDecoder m_decoder;
    };
#endif

#if defined(ENABLE_OPUS)
    class OpusPlayer : public AudioPlayer
    {
    public:
        OpusPlayer(int userid, StreamType stream_type, soundsystem::soundsystem_t sndsys,
                   useraudio_callback_t audio_cb, const AudioCodec& codec,
                   audio_resampler_t resampler);
        ~OpusPlayer() override;

        bool DecodeFrame(const EncFrame& enc_frame,
                         short* output_buffer, int n_samples) override;

    protected:
        void Reset() override;
        OpusDecode m_decoder;
    };
#endif

    using fragmentnums_t = std::vector<uint16_t>;

#if defined(ENABLE_VPX)

    class WebMPlayer
    {
    public:
        WebMPlayer(int userid, int stream_id);
        ~WebMPlayer();

        bool AddPacket(const VideoPacket& packet, size_t* n_packets = nullptr);
        std::unique_ptr<MsgBlock> GetNextFrame(const uint32_t* timestamp = nullptr);
        bool GetNextFrameTime(uint32_t* tm);

        static VideoCodec GetVideoCodec() ;
        media::VideoFormat GetVideoFormat() const;

        int GetVideoPacketRecv(bool reset);
        int GetVideoFramesRecv(bool reset);
        int GetVideoFramesLost(bool reset);
        int GetVideoFramesDropped(bool reset);

        uint8_t GetStreamID() const { return m_videostream_id; }

        uint32_t GetLastTimeStamp() const { return m_local_timestamp; }

    private:
        void ProcessVideoPacket(const VideoPacket& packet);
        void RemoveObsoletePackets();

        void DumpFragments();

        int m_userid = 0;
        int m_video_pkts_recv = 0;
        int m_videoframes_recv = 0;
        int m_videoframes_lost = 0;
        int m_videoframes_dropped = 0;

        uint8_t m_videostream_id = 0;
        uint32_t m_packet_no = 0;
        //local time stamp of latest packet to arrive
        uint32_t m_local_timestamp = 0;

        struct EncFrame
        {
            std::vector<char> enc_data;
            uint32_t packet_no = 0;
            EncFrame() = default;
        };

        //packetno -> video fragments (sorted by UINT32 wrap)
        using reassm_queue_t = std::map<uint32_t, video_fragments_t, W32LessComp>;
        reassm_queue_t m_video_fragments;

        //timestamp -> enc video frame (sorted by UINT32 wrap)
        using video_frames_t = std::map<uint32_t, EncFrame, W32LessComp >;
        video_frames_t m_video_frames;

        VpxDecoder m_decoder;
        bool m_decoder_ready = false;

        std::recursive_mutex m_mutex;
    };

    using webm_player_t = std::shared_ptr< WebMPlayer >;

#endif /* ENABLE_VPX */
} // namespace teamtalk

#endif
