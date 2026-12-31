#pragma once

#include <vine/vn_global.hpp>

// Export macro of the GameDemo kit: the content plugin and the tests link this library, and a Windows build needs
// every imported symbol marked. GAMEDEMO_KIT_LIB is stated by the library target and by nothing else.
#ifdef GAMEDEMO_KIT_LIB
#    define GAMEDEMO_KIT_API VN_EXPORT
#else
#    define GAMEDEMO_KIT_API VN_IMPORT
#endif

/**
 * @brief ABI revision of the GameDemo kit.
 *
 * @details
 * - Bumped when a signature, a struct's layout or an enum's width changes incompatibly.
 * - Revision 1 is the first published kit: level blocks, floor collision and the first-person player state.
 * - Revision 2 adds multi-level world collision (jump, gravity, stairs and ceilings), round collider footprints,
 *   the block variant field and the architectural block kinds.
 */
#define GAMEDEMO_KIT_ABI_VERSION 2u
