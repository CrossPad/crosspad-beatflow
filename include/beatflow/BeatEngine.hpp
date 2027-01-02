// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/* Beat Flow's sequencer, run inside the audio render: the render is the one
 * writer of the beat's events, so nothing is locked. Pads and the screen hand
 * it hits and commands through two single-producer rings; the screen reads
 * the events back through a sequence count (readSeq()).
 *
 * Recording is always an overdub: a hit lands in its track at once, marked
 * fresh so the pass it was played in does not play it a second time; at the
 * loop's end the marks go and the pass is one UNDO step. */

#include "beatflow/BeatTypes.hpp"

#include <atomic>
#include <cstdint>

namespace beatflow {

/// Between two beats, on a beat, on a bar's first.
enum class Click : uint8_t { Between, Beat, Bar };

/// What the sequencer plays through: the node that owns the sounds.
class ISounds {
public:
    virtual ~ISounds() = default;
    /// @p track's @p id (pad, slice, note) at @p vel, @p offset frames into
    /// the block being rendered.
    virtual void trigger(uint8_t track, uint8_t id, uint8_t vel, uint32_t offset) = 0;
    /// A held note ends (808, PITCH).
    virtual void release(uint8_t track, uint8_t id, uint32_t offset) = 0;
    /// The metronome.
    virtual void click(Click kind, uint32_t offset) = 0;
    /// A frozen track's audio: @p frames stereo frames from @p pcm, at
    /// @p offset into the block.
    virtual void stream(uint8_t track, const int16_t* pcm, uint32_t offset, uint32_t frames) {
        (void)track; (void)pcm; (void)offset; (void)frames;
    }
};

/// A pad's hit or release, from the pads' task.
struct Hit {
    uint8_t track = 0;
    uint8_t id    = 0;
    uint8_t vel   = 0;   ///< 0: release
    bool    finger = false;   ///< a pad held down: note repeat plays it on, its release is to come
};

/// The metronome's settings (CmdType::Metronome).
enum class Metro : uint8_t {
    On,
    Always,    ///< in PLAY too, not only while a track records
    Division,  ///< clicks a beat: 1, 2, 4
    CountIn,   ///< bars counted before a REC that starts the transport: 0..2, heard whether it is on or not
};

enum class CmdType : uint8_t {
    Play, Stop, Record, SetBpm, SetSwing, SetQuant, Queue, Select, NewSeq, CopySeq,
    SetBars, Rename, Undo, ClearPad, ClearTrack, Mute, Solo, Chain, ChainAdd, ChainClear,
    // NewSeq a: the place, taken if it is free; 0: the first free one
    Metronome,                   ///< a: a Metro, b: its value
    Load,
    Double,    ///< a: the sequence; twice as long, its notes in both halves, one UNDO step
    SetStep,   ///< a: the track, ev: its step in the current sequence -- on, or its vel and len; vel 0: off
    Repeat,    ///< a: ticks between the hits of a held pad, 0: off
    Freeze,   ///< a: the track; ptr: a FrozenAudio (nullptr: thaw)
    DeleteSeq,   ///< a: the sequence, out of the beat and out of the chain; the last one stays. One UNDO step
    ChainRepeats,   ///< a: the chain's step, b: its repeats, 0: the step goes
    ChainMove,      ///< a: the chain's step, b: the one it changes places with
};

struct Cmd {
    CmdType type{};
    uint8_t a = 0, b = 0;
    float   f = 0.0f;
    char    text[12] = {};
    Event   ev{};                ///< SetStep
    const void* ptr = nullptr;   ///< Load: a BeatData to copy in, nullptr: an empty one
};

/// The whole beat as a file holds it (BeatFile): what Load copies in.
struct BeatData {
    float     bpm      = 90.0f;
    uint8_t   swing    = 0;          ///< 0..100
    Quant     quant    = Quant::Sixteenth;
    Seq       seqs[kSeqs];
    ChainStep chain[kChainMax];
    uint8_t   chainLen = 0;
};

/// A tick's sleep, for who waits on the render.
void aTick();

class BeatEngine {
public:
    [[gnu::cold]] BeatEngine();

    void setSounds(ISounds* s) { sounds_ = s; }
    void setSampleRate(uint32_t sr);

    // ── producers ────────────────────────────────────────────────────────
    /// The pads' task; false when the ring is full.
    bool pushHit(const Hit& h);
    /// The screen's thread; false when the ring is full.
    bool pushCmd(const Cmd& c);

    // ── the render ───────────────────────────────────────────────────────
    /// One block: commands, hits (played at once, recorded when armed), the
    /// sequence's events in the block, the loop's end.
    void process(uint32_t frames);

    // ── readers (any thread) ─────────────────────────────────────────────
    struct Status {
        bool    playing  = false;
        int8_t  rec      = -1;      ///< the track recording (kFxLane: the effects), -1 none
        uint8_t current  = 0;       ///< the sequence playing (or edited, stopped)
        int8_t  queued   = -1;
        uint8_t chainPos = 0;
        uint8_t chainLeft = 0;      ///< times the chain's step plays still, this one too; 0: the chain comes in at the loop's end
        bool    chainOn  = false;
        float   bpm      = 90.0f;
        uint8_t swing    = 0;
        Quant   quant    = Quant::Sixteenth;
        uint16_t tick    = 0;       ///< in the current sequence
        uint8_t bars     = 2;
        bool    metronome = true;
        uint8_t countIn = 0;        ///< beats still to count before REC's first bar, 0: none
        bool    mute[kTracks] = {};
        bool    solo[kTracks] = {};
        uint16_t undoSteps = 0;
        uint32_t gen     = 0;       ///< moves with every write to the events (a loop's end too)
        uint32_t loads   = 0;       ///< Loads carried out: their beats are read and can go
        uint32_t edits   = 0;       ///< moves only when the beat itself changed: what a save is due on
        const FrozenAudio* frozen[kTracks] = {};   ///< what the engine holds (free the rest)
        bool    frozenLive[kTracks] = {};          ///< ... and plays now
    };
    Status status() const;
    /// A consistent copy of sequence @p s; false out of range.
    bool readSeq(int s, Seq& out) const;
    /// Sequence @p s without its events: what a slot on screen shows.
    struct SeqInfo {
        char    name[12] = {};
        uint8_t bars = 2;
        bool    used = false;
        uint16_t events = 0;   ///< on all its tracks
        uint16_t pic[kTracks] = {};   ///< where each track plays: its length in sixteen parts, a bit each
    };
    bool readSeqInfo(int s, SeqInfo& out) const;
    /// The chain; @p out holds kChainMax steps. Its length.
    uint8_t readChain(ChainStep* out) const;
    /// A consistent copy of the whole beat (for a save).
    void readBeat(BeatData& out) const;
    /// The track sounds now: not muted, not left out by a solo.
    bool audible(uint8_t track) const;
    /// Frames of sequence @p s's loop at the tempo and rate set now.
    uint32_t loopFrames(int s) const;
    /// The render's: frames a quarter, and into the loop.
    uint32_t beatFrames() const { return tickToSample(kPpq); }
    uint32_t position() const { return pos_; }
    /// ... the sequence it plays, and whether what it triggers is a finger's hit.
    uint8_t current() const { return cur_; }
    bool    hitting() const { return hitting_; }
    /// The render's, before each block: the effects held by hand (a MasterFx a
    /// bit) at @p amount. While kFxLane records they go into the sequence.
    void holdFx(uint16_t held, uint8_t amount);
    /// ... after it: those the sequence holds, and the AMOUNT of the last begun.
    uint16_t sequencedFx(uint8_t& amount) const;

private:
    /// A pass recorded or a step set; with @c removed a step taken out; with
    /// @c bars a sequence doubled from that many (no events in the pool). With
    /// @c what the chain as it was before is in the pool, for an edit of it
    /// or for sequence @c seq deleted; or @c seq was made (nothing in the pool).
    enum class Of : uint8_t { Events, Chain, Deleted, Made };
    struct UndoEntry { uint8_t seq, track; uint16_t first, count; uint8_t bars = 0; bool removed = false; Of what = Of::Events; };
    struct ChainWas { ChainStep step[kChainMax]; uint8_t len, on, current; };
    static constexpr int kHitRing = 64, kCmdRing = 32, kUndoMax = 32, kUndoPool = 4096;

    /// Cold: once a press, not once a block -- small rather than fast, as the image is PSRAM.
    [[gnu::cold]] void runCmd(const Cmd& c);
    [[gnu::cold]] void runHit(const Hit& h);
    void fireRange(uint32_t a, uint32_t b, uint32_t base);
    /// The count before REC: @p n frames of it from @p done; the loop stands at its start.
    void countIn(uint32_t n, uint32_t done);
    void loopEnd();
    void endPass();
    void pushUndo(const UndoEntry& u);
    void forget(uint8_t seq, uint8_t track = 0xFF);
    /// The oldest step of UNDO goes, its events with it.
    void dropOldest();
    /// @p seq was free and holds another one from now on: UNDO takes that away.
    [[gnu::cold]] void made(uint8_t seq);
    [[gnu::cold]] void pushChain(Of what, uint8_t seq);
    [[gnu::cold]] void undoChain(const UndoEntry& u);
    [[gnu::cold]] void findBlock();
    [[gnu::cold]] void deleteSeq(uint8_t seq, bool undoable = true);
    /// The chain without step @p at, or (0xFF) without those of sequences not used.
    [[gnu::cold]] void cutChain(uint8_t at = 0xFF);
    /// Another sequence plays at once, from its start.
    void jumpTo(uint8_t seq);
    int firstUsed() const;
    /// The effects held while they are recorded end at @p end, a tick of the sequence.
    [[gnu::cold]] void closeFx(uint32_t end);
    [[gnu::cold]] void recordFx(uint8_t fx, uint32_t end);
    /// Into the pass under way.
    void record(uint8_t track, const Event& e);
    [[gnu::cold]] void setStep(uint8_t track, const Event& ev);
    // Note repeat: the pads held, each on every line of the grid while the beat plays, by its own clock while not.
    struct Rep { uint8_t track, id, vel; uint32_t left; };
    void fireRepeats(uint32_t a, uint32_t b, uint32_t done);
    void fireRepeat(const Rep& r, uint16_t tick, uint32_t offset, uint32_t into);
    void soundRepeat(const Rep& r, uint32_t offset, uint32_t into);
    void repeatStopped(uint32_t frames);
    uint16_t repeatLen(uint8_t track) const { return isMelodic(track) ? (uint16_t)(repeat_ * 3 / 4) : 0; }
    /// The notes whose length has played, @p n frames on from @p done.
    void endNotes(uint32_t n, uint32_t done);
    /// Ends the held notes of @p track (all with 0xFF).
    void releaseHeld(uint8_t track, uint32_t offset);
    bool frozenNow(uint8_t track) const;
    /// Drops the freeze of @p track (all with 0xFF) in sequence @p seq.
    void thaw(uint8_t seq, uint8_t track);
    uint32_t tickToSample(uint32_t tick) const;
    uint32_t loopSamples() const;
    uint16_t nowTick() const;
    void beginWrite() { gen_.fetch_add(1, std::memory_order_acq_rel); }
    void endWrite()   { gen_.fetch_add(1, std::memory_order_release); }

    ISounds* sounds_ = nullptr;
    uint32_t sr_ = 44100;
    uint64_t sptQ16_ = 0;          ///< samples a tick, 16.16

    // The beat -- written by the render only.
    BeatData beat_;
    // Transport (render).
    bool     playing_ = false;
    int8_t   rec_ = -1;
    uint8_t  cur_ = 0;
    int8_t   queued_ = -1;
    bool     chainOn_ = false;
    uint8_t  chainPos_ = 0, chainLeft_ = 0;
    uint32_t pos_ = 0;             ///< samples into the loop
    bool     metronome_ = true, metroAlways_ = false;
    uint8_t  metroDiv_ = 1, countBars_ = 0;
    bool     hitting_ = false;
    uint32_t lead_ = 0;            ///< frames of the count still to go
    bool     mute_[kTracks] = {}, solo_[kTracks] = {};
    bool     passHits_ = false;    ///< the pass under way recorded something
    uint16_t passFirst_ = 0;       ///< its first event in the undo pool
    // Held notes (808, PITCH): track, id, the tick it started, frames left (sequenced) or 0 (a finger's).
    struct Held { uint8_t track; uint8_t id; bool live; uint32_t left; uint16_t startTick; };
    static constexpr int kHeldMax = 2 * kPads;
    Held     held_[kHeldMax] = {};
    uint8_t  heldCount_ = 0;
    Rep      reps_[kPads] = {};
    uint8_t  repCount_ = 0;
    uint16_t repeat_ = 0;
    // Undo: passes, newest last; their events in one pool.
    UndoEntry undo_[kUndoMax] = {};
    uint16_t undoCount_ = 0;
    Event    pool_[kUndoPool];
    uint16_t poolUsed_ = 0;
    const FrozenAudio* frozen_[kTracks] = {};
    // The effects being recorded: which, since what tick, at what AMOUNT.
    uint16_t fxDown_ = 0;
    uint16_t fxFrom_[16] = {};
    uint8_t  fxAmount_[16] = {};

    // Rings.
    Hit hits_[kHitRing];
    std::atomic<uint32_t> hitHead_{0}, hitTail_{0};
    Cmd cmds_[kCmdRing];
    std::atomic<uint32_t> cmdHead_{0}, cmdTail_{0};

    // Published for readers.
    std::atomic<uint32_t> gen_{0};
    std::atomic<uint32_t> statusGen_{0};
    Status pub_;
    uint32_t edits_ = 0, loads_ = 0;
    void publish();
};

} // namespace beatflow
