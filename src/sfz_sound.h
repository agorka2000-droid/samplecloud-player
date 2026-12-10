#pragma once
// The sound side of a loaded program, for the Mapping page's Structure view and Sound panel: which
// opcodes make up an amp envelope, a filter, ...; where in the global > master > group > region
// chain each value is set; the program's hierarchy; and the small text edits that set or remove
// one opcode in the .sfz as it is written, leaving the rest of the file as it was.

#include "key_map.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scp
{

enum class SoundScale
{
    Linear,
    Time,      ///< seconds, a logarithmic slider
    Frequency, ///< Hz, a logarithmic slider
};

struct SoundParam
{
    const char* opcode; ///< canonical name
    const char* label;  ///< under the slider
    const char* name;   ///< in the tooltip
    float def;          ///< what sfizz uses when nothing sets it
    float lo, hi;       ///< the slider's range (a value outside widens it)
    SoundScale scale;
    const char* unit;
    const char* tip;
};

enum ModuleId
{
    kAmpEnv,
    kFilter,
    kFilterEnv,
    kPitchEnv,
    kAmplifier,
    kFilter2,
    kLfo,
    kFlexEg,
    kEq,
    kModuleCount
};

struct ModuleSpec
{
    const char* title;      ///< "Amp envelope"
    const char* shortTitle; ///< a column of the Structure view
    const char* tip;
    bool envelope;                ///< params: [depth,] delay, attack, hold, decay, sustain, release
    std::vector<SoundParam> params; ///< empty: shown, not edited with sliders
};

/// Indexed by ModuleId.
const std::vector<ModuleSpec>& Modules();

/// fil1_type, filtype -> fil_type; cutoff1 -> cutoff; resonance1 -> resonance; fil1_x -> fil_x;
/// ampeg_veltoattack -> ampeg_vel2attack. Other names as they are.
std::string CanonicalOpcode(std::string_view opcode);
/// The module an opcode (any spelling) belongs to; -1 for mapping, sample and the rest.
int ModuleOf(std::string_view opcode);

enum Level
{
    kRegion,
    kGroup,
    kMaster,
    kGlobal,
    kLevelCount
};
const char* LevelName(int level);

/// The blocks a region was built from, by Level; -1 where it has none.
using Chain = std::array<int, kLevelCount>;
Chain ChainOf(const sfz::Sfizz::RegionSummary& r);

struct Found
{
    int level = -1; ///< -1: set nowhere, the default plays
    int block = -1;
    int opcode = -1; ///< index into the block's opcodes
};
/// Where the value of an opcode (canonical name) comes from for the block at `fromLevel` of a
/// chain: that block or one above it. In one block the last one counts.
Found FindValue(const ProgramMap& prog, const Chain& chain, int fromLevel, std::string_view canonical);
/// The last opcode in a block with that canonical name; -1 if none.
int FindInBlock(const sfz::Sfizz::SourceBlock& block, std::string_view canonical);

/// One change to one file: the text from (line, column) to (endLine, endColumn) becomes `text`;
/// an insertion when the two are the same. Lines from 1, columns in bytes from 0, as sfizz reads.
struct TextEdit
{
    std::string file; ///< empty: nothing to do
    int line = 0, column = 0;
    int endLine = 0, endColumn = 0;
    std::string expect;      ///< what the range holds now; checked before the change
    std::string text;        ///< what goes there
    bool eatSpace = false;   ///< a removal: take the blank before it (or after it) along
};
/// Sets the opcode in a block: the value is replaced where it is written, or `name=value` is
/// added after the last opcode of the same module in the block (or after the header).
TextEdit SetOpcodeEdit(const ProgramMap& prog, int block, std::string_view canonical, const std::string& value);
/// Takes the opcode out of a block (the last one with that name), so the block inherits it.
TextEdit RemoveOpcodeEdit(const ProgramMap& prog, int block, std::string_view canonical);
/// Applies an edit to a file's content. False, with a reason, if the text is not what was read
/// (the file changed, or the value is written with a $variable).
bool ApplyTextEdit(std::string& content, const TextEdit& e, std::string& error);
/// Several edits of one file, made against the text as it was read: all of them or none.
bool ApplyTextEdits(std::string& content, const std::vector<TextEdit>& edits, std::string& error);
/// Sets several opcodes in a block at once and takes others out (every one with that name).
/// Values written there change in place; new ones go after the block's last opcode, so they count
/// over what the block already says (a key= before them, say).
std::vector<TextEdit> SetOpcodesEdits(const ProgramMap& prog, int block, const std::vector<std::pair<std::string, std::string>>& values,
                                      const std::vector<std::string>& removes = {});

/// A number as it is written into the file: no more digits than it needs.
std::string FormatOpcodeValue(float v, const SoundParam& p);
/// A value read from the file; `fallback` if it is not a number.
float ParseOpcodeValue(const std::string& s, float fallback);

/// The program's hierarchy: global > master > group > region, from what the regions were built
/// from. Roots have parent -1; children in the order they were read.
struct TreeNode
{
    int level = kRegion;
    int block = -1;
    int region = -1; ///< for a region node: its index in ProgramMap::regions
    int parent = -1;
    std::vector<int> children;
    int regions = 0;                         ///< regions under it (1 for a region)
    int firstRegion = -1;                    ///< one of them, for the chain above it
    std::array<int, kModuleCount> set{};     ///< opcodes of each module the block sets itself
};
std::vector<TreeNode> BuildTree(const ProgramMap& prog);

} // namespace scp
