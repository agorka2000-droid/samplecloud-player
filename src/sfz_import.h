#pragma once
// A new instrument from a handful of audio files: where each one goes on the keyboard (its note
// from the file name or the file's own data, else one key each like a drum kit), velocity layers
// and round robins from the names (pp/mf/ff, v1..v4, rr1..rr3), and the .sfz that plays them.

#include <functional>
#include <string>
#include <vector>

namespace scp
{

/// Whether a path is an audio file the player can import (WAV, AIFF, FLAC, OGG).
bool IsAudioFile(const std::string& utf8Path);

/// The note a file name names: "Piano_C4_mf", "cello-F#2", "Bb3", "c-1" (c4 = 60, or c3 = 60 with
/// c3Is60). -1 if none.
int NoteFromName(const std::string& stem, bool c3Is60 = false);
/// A note name without an octave as a word of the name ("Piano Eb", "Bass_F#"): 0 = C .. 11 = B;
/// -1 if none.
int PitchClassFromName(const std::string& stem);
/// The note a file says it was recorded on (a WAV's "smpl" chunk, an AIFF's "INST"); -1 if it
/// says nothing.
int FileRootNote(const std::string& utf8Path);

struct ImportSample
{
    enum class From
    {
        Name,  ///< the file name
        File,  ///< the file's sampler data
        Detected, ///< the pitch sample.cloud found in it
        Order, ///< none of them: one key each, in name order
        User,  ///< set by hand
    };
    std::string path;    ///< UTF-8
    std::string stem;    ///< file name without the extension
    int fileRoot = -1;   ///< from the file
    int pitchHint = -1;  ///< a pitch found by listening (sample.cloud's analysis); -1 if none
    std::string credit;  ///< who made it, for the .sfz's header; empty if nothing to say
    int root = -1;
    From from = From::Order;
    std::string dynamic; ///< what made its velocity layer ("mf", "v3"); empty if none
    int dynamicRank = 0; ///< soft to loud
    int round = 0;       ///< 0-based, among the files on the same key and layer
    int rounds = 1;
    int lokey = 0, hikey = 127, lovel = 1, hivel = 127; ///< worked out by LayOut
};

struct ImportPlan
{
    std::vector<ImportSample> samples;
    bool c3Is60 = false; ///< octave numbering of the names
    int layers = 1;      ///< velocity layers
    int maxRounds = 1;
    bool drumKit = false; ///< no notes found: one key each
    bool useFileRoots = false; ///< the WAVs' notes differ, so they mean something
};

/// Reads the names (and the WAVs' root notes) and lays the samples out.
ImportPlan PlanImport(const std::vector<std::string>& utf8Paths, bool c3Is60 = false);
/// Works out keys, velocities and rounds again, after roots changed by hand or the numbering.
void LayOut(ImportPlan& plan);
/// The .sfz text; `samplePaths` as they are to be written, one per sample.
std::string ImportSfzText(const ImportPlan& plan, const std::vector<std::string>& samplePaths, const std::string& name);
/// A name that can be a file name everywhere: no / \ : * ? " < > |, not empty.
std::string SafeFileName(const std::string& name);
/// Writes the instrument to <parent>/<name>/<name>.sfz (" 2", " 3", ... if that folder is taken),
/// the samples copied into its "samples" folder, or referred to where they are. Returns the
/// .sfz's path (UTF-8); empty, with a reason, if it could not (and nothing left behind).
/// `progress` hears (samples done, all of them) before each one and at the end; false cancels.
std::string CreateInstrument(const ImportPlan& plan, const std::string& parentUtf8, const std::string& name, bool copySamples, std::string& error,
                             const std::function<bool(size_t, size_t)>& progress = {});

} // namespace scp
