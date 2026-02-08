#pragma once
// ============================================================================
//  ENT Format Definitions for Ultimate Spider-Man (2005) PC
// ============================================================================
//
//  The .ENT file is a raw serialized memory dump of the game's entity objects.
//  
//  Key characteristics:
//  - Section marker:  0x7ACE5BAD (little-endian) delimits object boundaries
//  - Debug patterns:  0xCDCDCDCD = uninitialized heap (MSVC debug)
//                     0xE3E3E3E3 = freed/padding memory
//  - Data types:      IEEE 754 floats (quaternions, matrices, scalars)
//                     uint32 hashes / IDs
//                     Null-terminated ASCII strings (effect paths, shader names)
//  - Entity name:     Stored near file tail as null-terminated string
//
//  Known string fields found in ENT files:
//    - Effect paths:    "effects/aeps/fx_genhit_med", "effects/aeps/fx_genblock_sm"
//    - Shader names:    "shaded_tongue", "shaded_tentacles"
//    - FX references:   "fx_hit_02", "fx_sm_sense", "fx_halo_09", "fx_halfring"
//    - Action names:    "make_motion_trail", "make_wall_damage", "block"
//    - Sense triggers:  "spidey_sense_effect_start", "spidey_sense_effect_stop"
//    - Entity names:    "ultimate_spiderman000", "venom000"
//
// ============================================================================

#ifndef ENT_FORMAT_H
#define ENT_FORMAT_H

#include <cstdint>
#include <vector>
#include <string>

namespace ent {

    static constexpr uint32_t SECTION_MARKER  = 0x7ACE5BAD;
    static constexpr uint32_t UNINIT_PATTERN  = 0xCDCDCDCD;
    static constexpr uint32_t FREED_PATTERN   = 0xE3E3E3E3;
    static constexpr uint32_t BADFOOD_1       = 0x5BADF00D;
    static constexpr uint32_t BADFOOD_2       = 0x6BADF00D;

    // A single 4-byte value with type annotation
    enum class ValueType : uint8_t {
        Raw,        // Unknown / opaque uint32
        Float,      // IEEE 754 float
        Int,        // Signed int32
        UInt,       // Unsigned uint32
        StringStart,// First dword of a string region
        Marker,     // 0x7ACE5BAD
        DebugFill,  // 0xCDCDCDCD or 0xE3E3E3E3
        Zero,       // All zeros
    };

    // Represents one section between markers (or before first / after last marker)
    struct Section {
        uint32_t offset;               // Byte offset in original file
        std::vector<uint8_t> data;     // Raw bytes of this section
        std::string label;             // Optional descriptive label
    };

    // Full parsed ENT file
    struct EntFile {
        std::string source_filename;
        uint32_t file_size;
        std::vector<Section> sections;
        std::string entity_name;       // Extracted entity name (from tail)

        // Embedded strings found during analysis
        struct EmbeddedString {
            uint32_t offset;           // Absolute file offset
            std::string value;
        };
        std::vector<EmbeddedString> strings;
    };

} // namespace ent

#endif // ENT_FORMAT_H
