// Bassline YF-21 - Copyright (C) 2026 LexLongcoding
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once
#include "Pattern.h"
#include <cmath>

// The step clock. Position is counted in 16th-note steps (a host's ppq * 4), so it
// can follow the DAW exactly. tick() runs once per sample and reports note events.
//
// 303 rules: a step with SLIDE holds its gate into the next step (if that step is a
// note) and the next note glides in without retriggering the envelopes. A TIE step
// plays nothing new: the note before it is held through it (a tie after a rest stays
// silent). A SLIDE on the note or on any of its tied steps glides into the note after
// the tie, as on the 303 (where slide belongs to the note). A REST
// step closes the gate. GATE sets how long other notes are held (fraction of a step).
class Sequencer
{
public:
    struct Event
    {
        enum Type { NoteOn, NoteOff } type = NoteOff;
        int note = 0;
        bool accent = false, legato = false;
    };

    // stepOffset: absolute step that plays pattern step 1 (0 = locked to the bar).
    // late: a step that started up to this many steps ago still plays (now, slightly late)
    // rather than being skipped - host positions arrive once per audio block.
    void start (int newSlot, double position, long long stepOffset, double late = 0.0)
    {
        slot = newSlot;
        offset = stepOffset;
        running = true;
        gateOpen = slideHold = chainSlide = false;
        suppress = -1;
        jumpTo (position, late);
    }

    void stop() { running = false; gateOpen = slideHold = false; playingStep = -1; }
    void setSlot (int s) { slot = s; }       // seamless switch (keeps position)

    bool isRunning() const { return running; }
    int getSlot() const { return slot; }
    int getPlayingStep() const { return playingStep; }
    double getPosition() const { return pos; }
    long long getOffset() const { return offset; }

    void setTiming (double stepsPerSampleIn, float swingIn, float gateIn)
    {
        stepsPerSample = stepsPerSampleIn;
        swing = swingIn;
        gate = gateIn;
    }
    void setTranspose (int semis) { transpose = semis; }

    // Follow the host: jump only when the position really moved (loop / locate).
    // A jump by a whole number of pattern lengths (a DAW loop that's a multiple of the
    // pattern) just moves the clock: nothing is skipped or played twice.
    void follow (double hostPosition, double late, int patternLength)
    {
        const double d = pos - hostPosition;
        if (std::fabs (d) <= 0.05)
        {
            pos = hostPosition;
            return;
        }
        const auto whole = static_cast<long long> (std::llround (d));
        const long long period = patternLength % 2 == 0 ? patternLength : 2LL * patternLength;   // keeps swing parity
        if (std::fabs (d - static_cast<double> (whole)) < 0.05 && period > 0 && whole % period == 0)
        {
            pos = hostPosition;
            nextIndex -= whole;
            nextTime = stepTime (nextIndex);
            gateOffAt -= static_cast<double> (whole);
            if (suppress >= 0) suppress -= whole;
            return;
        }
        jumpTo (hostPosition, late);
    }

    // First absolute step that starts at or after `position - late`.
    long long firstStepFrom (double position, double late = 0.0) const
    {
        const double from = position - late - 1.0e-9;
        long long k = static_cast<long long> (std::floor (position));
        while (stepTime (k) < from) ++k;
        while (stepTime (k - 1) >= from) --k;
        return k;
    }

    // Live recording: the absolute step nearest to now.
    long long nearestStep() const
    {
        const long long next = nextIndex, prev = nextIndex - 1;
        return (pos - stepTime (prev)) <= (stepTime (next) - pos) ? prev : next;
    }
    int patternIndex (long long absStep, int length) const
    {
        long long i = (absStep - offset) % length;
        if (i < 0) i += length;
        return static_cast<int> (i);
    }
    void suppressStep (long long absStep) { suppress = absStep; }   // already played live

    int tick (const Pat::Bank& bank, Event* out)
    {
        if (! running) return 0;
        int n = 0;

        if (gateOpen && ! slideHold && pos >= gateOffAt)
        {
            out[n++] = { Event::NoteOff, 0, false, false };
            gateOpen = false;
        }

        if (pos >= nextTime)
        {
            const long long k = nextIndex;
            const int len = bank.length (slot);
            const int idx = patternIndex (k, len);
            const auto s = bank.get (slot, idx);
            playingStep = idx;

            if (s.gate && k != suppress)
            {
                const auto next = bank.get (slot, (idx + 1) % len);
                if (! s.isTie())
                {
                    out[n++] = { Event::NoteOn, s.midiNote() + transpose, s.accent, slideHold && gateOpen };
                    gateOpen = true;
                    chainSlide = s.slide;
                }
                else
                    chainSlide = chainSlide || s.slide;   // a slide anywhere on a tied note carries to its end
                if (gateOpen)   // a tie extends whatever is sounding; after a rest it stays silent
                {
                    // hold the gate into the next step when it ties on, or when the note slides and the
                    // next step plays (the slide happens at the end of the whole tied note)
                    slideHold = next.gate && (next.isTie() || chainSlide);
                    gateOffAt = stepTime (k) + gate;
                }
            }
            else if (! s.gate)
            {
                if (gateOpen) out[n++] = { Event::NoteOff, 0, false, false };
                gateOpen = slideHold = false;
            }
            nextIndex = k + 1;
            nextTime = stepTime (nextIndex);
        }

        pos += stepsPerSample;
        return n;
    }

    // Swing delays every second 16th by up to half a step (50% .. 75% shuffle).
    double stepTime (long long k) const { return static_cast<double> (k) + ((k & 1) ? swing * 0.5 : 0.0); }

private:
    void jumpTo (double position, double late = 0.0)
    {
        if (gateOpen)          // a held note doesn't survive a jump: close it on the next tick
        {
            slideHold = false;
            gateOffAt = position;
        }
        pos = position;
        nextIndex = firstStepFrom (position, late);
        nextTime = stepTime (nextIndex);
    }

    bool running = false, gateOpen = false, slideHold = false;
    bool chainSlide = false;     // the sounding note (or one of its ties) has SLIDE
    int slot = 0, playingStep = -1, transpose = 0;
    long long offset = 0, nextIndex = 0, suppress = -1;
    double pos = 0.0, nextTime = 0.0, gateOffAt = 0.0, stepsPerSample = 0.0;
    float swing = 0.0f, gate = 0.55f;
};
