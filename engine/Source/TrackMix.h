/*
  Clarus - the mixer's program tracks.

  Four tracks carry the sound of programs the user puts on them (a game, a
  music player, a chat app). Each track has a volume and a mute, and two
  places it can go:
    - "send":   added to the cleaned voice, so others hear it through the virtual mic
    - "listen": played on one of the user's own outputs (headset, speakers)

  The mic itself is not one of these tracks: its sound to others is the voice
  chain's output, untouched, and "Hear myself" sets where the user hears it
  (setVoiceGain below). When no program plays on a track that is sent, the
  virtual mic gets exactly the same samples as before the mixer existed.

  Streamer mode adds a second mix, the stream mix, where each track has its own
  volume. It goes to the virtual mic or to an output of its own (for OBS). The
  sound of a program arrives here after its Windows volume, which is what the
  user hears, so the stream mix first undoes that volume ("boost") and then
  applies its own.

  Every volume change, mute, send or listen switch fades over one audio block,
  so nothing clicks.

  Thread use:
    setTrack(), setVoiceGain(), setSlotInUse()   control thread
    addSends(), buildListen(), slotInUse()       main device's audio thread
*/

#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>

namespace clarus
{

/** Decides when a track's boost may change. The program's Windows volume takes
    about 0.1 s to show up in its captured sound. A lower boost applies at once
    (before the program gets louder), a higher one only when the quieter sound has
    arrived, so the stream can dip for a moment but never jumps up. Control thread. */
class BoostDelay
{
public:
    static constexpr double delayMs = 150.0;

    float get() const noexcept { return applied; }

    /** Call before the program's volume changes. */
    void lower (float boost)
    {
        while (count > 0 && queue[(size_t) (count - 1)].boost > boost)
            --count;
        applied = juce::jmin (applied, boost);
    }

    /** Call after the program's volume has changed. */
    void raise (float boost, double nowMs)
    {
        const float newest = count > 0 ? queue[(size_t) (count - 1)].boost : applied;
        if (boost <= newest)
            return;
        if (count == (int) queue.size())
            queue[(size_t) (count - 1)] = { boost, nowMs };   // full: wait a little longer instead
        else
            queue[(size_t) count++] = { boost, nowMs };
    }

    /** Returns true if the boost changed. */
    bool tick (double nowMs)
    {
        int due = 0;
        while (due < count && nowMs - queue[(size_t) due].time >= delayMs)
            applied = queue[(size_t) due++].boost;
        for (int i = due; i < count; ++i)
            queue[(size_t) (i - due)] = queue[(size_t) i];
        count -= due;
        return due > 0;
    }

private:
    struct Step { float boost = 1.0f; double time = 0.0; };
    std::array<Step, 32> queue;
    int count = 0;
    float applied = 1.0f;
};

class TrackMix
{
public:
    static constexpr int numTracks = 4;   // same as numAppTracks in AppAudio.h
    static constexpr int maxSlots = 6;    // outputs the user can listen on at once

    //==============================================================================
    /** Control thread. `slot` is the output that plays the track for the user, -1 for none. */
    void setTrack (int track, float gainDb, bool mute, bool send, bool listen, int slot) noexcept
    {
        if (track < 0 || track >= numTracks)
            return;

        auto& t = tracks[(size_t) track];
        const float g = juce::Decibels::decibelsToGain (gainDb, -60.0f);
        t.level = g;
        t.sendGain = (send && ! mute) ? g : 0.0f;
        t.listenGain = (listen && ! mute) ? g : 0.0f;
        t.slot = listen ? slot : -1;
    }

    /** Control thread. The stream mix goes to the virtual mic (toMic, in place of the
        sent tracks) or to an output slot (-1 = none). */
    void setStreamOutput (bool toMic, int slot) noexcept
    {
        streamToMic = toMic;
        streamSlot = slot;
    }

    /** Control thread: a track's volume in the stream mix (0 = not in it), and how much
        to turn its sound up first to undo the program's Windows volume. */
    void setStream (int track, float gain, float boost) noexcept
    {
        tracks[(size_t) track].streamGain = gain;
        tracks[(size_t) track].boost = boost;
    }

    /** Control thread: the output slot where the user listens to the stream mix (-1 = none). */
    void setPreviewSlot (int slot) noexcept { previewSlot = slot; }
    int getPreviewSlot() const noexcept { return previewSlot.load (std::memory_order_relaxed); }

    /** Control thread: undoes a program's Windows volume for the sent sound, while the
        user listens to the stream and the program itself is turned down. */
    void setSendBoost (int track, float boost) noexcept { tracks[(size_t) track].sendBoost = boost; }

    int getStreamSlot() const noexcept { return streamSlot.load (std::memory_order_relaxed); }

    /** What a track's captured level is multiplied by in the stream mix, for the meters. */
    float getStreamLevel (int track) const noexcept { return tracks[(size_t) track].streamNow.load(); }

    /** Control thread: how loud the voice plays on an output slot (0 = not at all). */
    void setVoiceGain (int slot, float gain) noexcept
    {
        if (slot >= 0 && slot < maxSlots)
            voiceGain[(size_t) slot] = gain;
    }

    /** Control thread: whether an output slot is open and wants a mix. */
    void setSlotInUse (int slot, bool inUse) noexcept
    {
        if (slot >= 0 && slot < maxSlots)
            slotUsed[(size_t) slot] = inUse;
    }

    /** Track volume without its mute, for the meters. */
    float getLevel (int track) const noexcept { return tracks[(size_t) track].level.load(); }

    //==============================================================================
    /** Audio thread, once per block before the mixes: settles each track's stream level.

        A program that has only just started, or that something else turned up, plays
        louder than the boost expects. No real sound goes past full scale by that much,
        so then the boost is dropped for a while (the volume is set again within two
        seconds) instead of sending a burst of noise to the stream. */
    void beginBlock (const float* const* trackL, const float* const* trackR, unsigned active, int numSamples) noexcept
    {
        for (int t = 0; t < numTracks; ++t)
        {
            auto& tr = tracks[(size_t) t];
            const float gain = tr.streamGain.load (std::memory_order_relaxed);
            const float send = tr.sendGain.load (std::memory_order_relaxed);
            float boost = tr.boost.load (std::memory_order_relaxed);
            float sendBoost = tr.sendBoost.load (std::memory_order_relaxed);
            const float most = juce::jmax (gain > 0.0f ? boost : 1.0f, send > 0.0f ? sendBoost : 1.0f);
            int& hold = holdSamples[(size_t) t];
            hold = juce::jmax (0, hold - numSamples);
            bool dropped = false;

            if (most > 1.0f && (active & (1u << t)) != 0)
            {
                const auto l = juce::FloatVectorOperations::findMinAndMax (trackL[t], numSamples);
                const auto r = juce::FloatVectorOperations::findMinAndMax (trackR[t], numSamples);
                const float peak = juce::jmax (-l.getStart(), l.getEnd(), -r.getStart(), r.getEnd());

                if (peak * most > 2.0f)
                {
                    dropped = true;
                    hold = holdLength;
                }
            }

            if (hold > 0)
                boost = sendBoost = 1.0f;

            const float now = gain * boost;
            tr.streamNow = now;
            tr.sendNow = send * sendBoost;

            if (dropped)   // no fade down from the wrong level: that is the burst
            {
                const float mic = streamToMic.load (std::memory_order_relaxed) ? now : tr.sendNow.load();
                lastSend[(size_t) t] = juce::jmin (lastSend[(size_t) t], mic);
                for (const int slot : { getStreamSlot(), getPreviewSlot() })
                    if (slot >= 0)
                        lastListen[(size_t) slot][(size_t) t] = juce::jmin (lastListen[(size_t) slot][(size_t) t], now);
            }
        }
    }

    /** Audio thread: adds the sent tracks to the mix for the virtual mic.
        `active` has a bit for each track with a program playing on it.
        Returns true if anything was added. */
    bool addSends (float* left, float* right, const float* const* trackL, const float* const* trackR,
                   unsigned active, int numSamples) noexcept
    {
        bool added = false;
        const bool stream = streamToMic.load (std::memory_order_relaxed);

        for (int t = 0; t < numTracks; ++t)
        {
            auto& tr = tracks[(size_t) t];
            const float target = (stream ? tr.streamNow : tr.sendNow).load (std::memory_order_relaxed);
            float& last = lastSend[(size_t) t];

            if ((active & (1u << t)) == 0 || (last == 0.0f && target == 0.0f))
            {
                last = target;   // nothing playing, or silent all the way through
                continue;
            }

            addRamped (left,  trackL[t], last, target, numSamples);
            addRamped (right, trackR[t], last, target, numSamples);
            last = target;
            added = true;
        }

        return added;
    }

    bool slotInUse (int slot) const noexcept { return slotUsed[(size_t) slot].load (std::memory_order_relaxed); }

    /** Audio thread: what one output slot plays - the voice (if Hear myself uses
        this output) plus every track listened to there. */
    void buildListen (int slot, const float* voice, const float* const* trackL, const float* const* trackR,
                      unsigned active, float* outL, float* outR, int numSamples) noexcept
    {
        juce::FloatVectorOperations::clear (outL, numSamples);
        juce::FloatVectorOperations::clear (outR, numSamples);
        const bool stream = getStreamSlot() == slot || getPreviewSlot() == slot;   // the stream mix has the voice at full level

        {
            const float target = juce::jmax (voiceGain[(size_t) slot].load (std::memory_order_relaxed), stream ? 1.0f : 0.0f);
            float& last = lastVoice[(size_t) slot];

            if (last != 0.0f || target != 0.0f)
            {
                addRamped (outL, voice, last, target, numSamples);
                addRamped (outR, voice, last, target, numSamples);
            }
            last = target;
        }

        for (int t = 0; t < numTracks; ++t)
        {
            auto& tr = tracks[(size_t) t];
            const bool here = tr.slot.load (std::memory_order_relaxed) == slot;
            const float target = juce::jmax (here ? tr.listenGain.load (std::memory_order_relaxed) : 0.0f,
                                             stream ? tr.streamNow.load (std::memory_order_relaxed) : 0.0f);
            float& last = lastListen[(size_t) slot][(size_t) t];

            if ((active & (1u << t)) == 0 || (last == 0.0f && target == 0.0f))
            {
                last = target;
                continue;
            }

            addRamped (outL, trackL[t], last, target, numSamples);
            addRamped (outR, trackR[t], last, target, numSamples);
            last = target;
        }
    }

private:
    /** dst += src * gain, the gain moving in a straight line from g0 to g1 over the block. */
    static void addRamped (float* dst, const float* src, float g0, float g1, int n) noexcept
    {
        if (g0 == g1)
        {
            juce::FloatVectorOperations::addWithMultiply (dst, src, g1, n);
            return;
        }

        const float step = (g1 - g0) / (float) juce::jmax (1, n);
        float g = g0;
        for (int i = 0; i < n; ++i)
        {
            g += step;
            dst[i] += src[i] * g;
        }
    }

    struct Track
    {
        std::atomic<float> level { 1.0f }, sendGain { 0.0f }, listenGain { 0.0f };
        std::atomic<float> streamGain { 0.0f }, boost { 1.0f }, streamNow { 0.0f }, sendBoost { 1.0f }, sendNow { 0.0f };
        std::atomic<int> slot { -1 };
    };

    static constexpr int holdLength = 120000;   // 2.5 s at 48 kHz: a little longer than Main.cpp takes to look again

    std::array<Track, numTracks> tracks;
    std::array<std::atomic<float>, maxSlots> voiceGain {};
    std::array<std::atomic<bool>, maxSlots> slotUsed {};

    std::atomic<bool> streamToMic { false };
    std::atomic<int> streamSlot { -1 }, previewSlot { -1 };
    std::array<int, numTracks> holdSamples {};   // audio thread only

    // Audio thread only: the gain each fade starts from
    std::array<float, numTracks> lastSend {};
    std::array<float, maxSlots> lastVoice {};
    std::array<std::array<float, numTracks>, maxSlots> lastListen {};
};

} // namespace clarus
