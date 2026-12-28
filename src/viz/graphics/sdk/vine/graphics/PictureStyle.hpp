#pragma once
#include "graphics_global.hpp"

#include "AttachmentPolicy.hpp"
#include "ShadingMode.hpp"

VN_GRAPHICS_NS_BEGIN

/**
 * @brief WHAT THE PICTURE MEANS: the style a chain states on the passes that draw it (see PassChain::restyle).
 *
 * @details
 * - ONE VALUE FOR THE STYLE VERBS (`G4`): the shading mode, the viewport's backface-culling switch and the
 *   background colour travel together - `PassChain::style()` answers them and `PassChain::restyle()` states them, so
 *   a viewer diffs ONE value and a further picture-style switch is a field here instead of another parameter on every
 *   verb.
 * - THE CULL SWITCH IS A PASS STATE, NOT A MODE: `cull_backfaces` false leaves the picture's geometry passes with NO
 *   cull override (the content's authored cull mode applies); true states `CullMode::Back` on them (see
 *   PassRenderState::cullMode, ADR-2026-12-21).
 * - THE BACKGROUND IS THE PICTURE PASS' CLEAR COLOUR (see AttachmentPolicy): it lands on `PassChain::picturePass()` -
 *   the forward content pass, or the deferred lighting pass behind a presenting copy - so the empty pixels follow the
 *   same statement as the picture's shading. It is linear light, like every colour the graphics module takes.
 * - IT IS THE PICTURE HALF OF `appfw`'s `ViewStyle`: the viewer's style also carries overlay visibility
 *   (`show_gizmo`, `show_stats`), which are leaf-pass `enabled` flags the viewer owns and the chain does not map.
 */
struct VN_GRAPHICS_API PictureStyle {
    /// What the picture MEANS (see ShadingMode). `Lit` is the absent override, so every chain can express it.
    ShadingMode mode{ ShadingMode::Lit };

    /// Whether the picture's geometry passes cull BACK faces: true states `CullMode::Back` on them, false resets
    /// their cull override to the content's own word.
    bool cull_backfaces{ false };

    /// Colour the picture's empty pixels hold (linear light): attachment 0's clear colour on the picture pass.
    /// Defaults to the module's #333333 grey (see AttachmentPolicy::defaultClearColor).
    Colorf background{ AttachmentPolicy::defaultClearColor() };

    /**
     * @brief Answers whether the two pictures mean the same.
     *
     * @param other Style to compare with.
     * @return true when every field is equal.
     */
    bool operator==(const PictureStyle& other) const noexcept = default;
};

VN_GRAPHICS_NS_END
