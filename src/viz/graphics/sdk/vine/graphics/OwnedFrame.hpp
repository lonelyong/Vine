#pragma once
#include "graphics_global.hpp"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <vine/intrusive_ptr.hpp>
#include <vine/raw_ptr.hpp>

#include "Camera.hpp"
#include "DepthRange.hpp"
#include "DrawItem.hpp"
#include "FrameDescription.hpp"
#include "ImageInput.hpp"
#include "Light.hpp"
#include "PassSelection.hpp"
#include "RenderTarget.hpp"
#include "ShaderProgram.hpp"

VN_GRAPHICS_NS_BEGIN

class RenderPass;

/**
 * @brief One draw packet of an OWNED frame: the borrowed description's fields, each one held.
 *
 * @details
 * - The owned twin of @ref DrawPacket. Every handle is an owning one, so the value outlives the scene, the
 *   camera and the program value it was assembled from - which is what lets a caller build a frame on one thread, keep it,
 *   and hand it to an executor later (or serialise it, or record it). The commands are a `shared_ptr` in both forms:
 *   one collection is usually drawn by several passes, and ownership of it is already shared.
 *
 * @note
 * - Like AttachmentPolicy, this is a header-only value: every member is defined here, so there is no symbol to export and
 *   the type deliberately carries no VN_GRAPHICS_API (the DLL never instantiates it).
 */
struct OwnedDrawPacket {
    /// Which of the two drawings this packet issues (see DrawKind).
    DrawKind kind{ DrawKind::Scene };
    /// The view this draw is projected and lit with, as the VALUE the frame carries (`camera.present == false` = no
    /// draw). It is owned by being a value: no camera object has to outlive the frame for it to be replayable.
    View view{};
    /// Scene kind: the commands this draw issues (held; the collection owns its geometry and materials).
    std::shared_ptr<const std::vector<DrawItem>> commands;
    /// Fullscreen packet: the target whose colour attachments the program samples (held).
    intrusive_ptr<RenderTarget> source;
    /// Fullscreen packet: the fragment program to draw the source through, as the value the frame carries (held).
    ShaderProgramDescriptionPtr program_description;
    /// The lights this draw announces, as values, or null for NONE (see DrawPacket::light_values).
    LightSetPtr light_values;
};

/**
 * @brief What ONE pass of an owned frame issues: the borrowed @ref PassDraw with owning handles.
 *
 * @details
 * - Same shape, different ownership: `target` is held rather than borrowed, and the packets are @ref OwnedDrawPacket. Every
 *   other field is the borrowed shape's own value, copied verbatim - the program included, which crosses as a value
 *   (`ShaderProgramDescriptionPtr`) rather than a live object - so a value cannot dangle and no member can be forgotten.
 */
struct OwnedPassDraw {
    /// The off-screen target this pass draws into (held; null = the presenting surface).
    intrusive_ptr<RenderTarget> target;
    /// The sub-rectangle it draws into, or nullopt for the whole of it.
    std::optional<Viewport> viewport;
    /// The depth band its draws are mapped into, or nullopt for the whole depth buffer (see DepthRange).
    std::optional<DepthRange> depth_range;
    /// The attachment policy it announces, or nullopt for none (see AttachmentPolicy).
    std::optional<AttachmentPolicy> attachment_policy;
    /// This pass' state for the content it draws.
    PassRenderState state{};
    /// Which of a packet's commands this pass records (see PassSelection).
    PassSelection selection{ PassSelection::All };
    /// The program the pass draws all of its content with, as the value the frame carries (held; null = per-geometry programs).
    ShaderProgramDescriptionPtr program_override_description;
    /// The draw packets, in the order they happen.
    std::vector<OwnedDrawPacket> packets;
};

/**
 * @brief One pass of an OWNED frame: the engine's facts about it and what it issues, all held.
 *
 * @details
 * - The owned twin of @ref FrameDescription::Pass. `pass` is held (a backend may key retained per-pass state by
 *   it, and a recorded frame must not lose the identity it names), the inputs are the OWNING declarations
 *   (@ref ImageInput), and what the pass draws is @ref OwnedPassDraw (the owned twin of PassDraw).
 * - The inputs are declarations rather than resolved sources on purpose: resolving is what the engine does for a
 *   frame it is about to run, and an owned frame states what the host declared. @ref OwnedFrame::borrowed resolves
 *   them the same way a compiled frame carries them - except a `ImageInput::byName` entry, which names the
 *   ENGINE's registry and therefore resolves to nothing here: state the identity you hold (byTarget / byImage /
 *   byTexture) when the frame must outlive its producers.
 */
struct OwnedPass {
    /// The pass (its identity; held).
    intrusive_ptr<const RenderPass> pass;
    /// Where the pass stacks in its target (see FrameDescription::Pass::order).
    int order{ 0 };
    /// What its inputs are, in declaration order (owning declarations).
    std::vector<ImageInput> inputs;
    /// What the pass issues, or nullopt when it issues nothing at all.
    std::optional<OwnedPassDraw> draw;
};

/**
 * @brief ONE FRAME as an OWNED value: what a caller keeps when the producer's objects may go away.
 *
 * @details
 * - WHY IT EXISTS. `FrameDescription` is an EPHEMERAL, BORROWED snapshot: its pointers are valid only until the next
 *   compile, or for the duration of one `executeFrame()` call, and the executor contract says a frame is driven from
 *   the thread that owns the device. That shape is right for the engine's own path - it costs no reference counting
 *   per frame - and wrong for the three cases where a frame must outlive its producers: offline rendering, remote
 *   rendering (a worker thread or another process), and frame recording/replay. This is those cases' value.
 * - WHAT IT OWNS: the passes, their targets, the cameras their draws name and the program values they carry, the command collections (whose
 *   commands own their geometry and materials), the announced light values, and the input declarations. Nothing in it
 *   points at
 *   something it does not keep alive.
 * - HOW IT IS CONSUMED: @ref borrowed() hands the backend-facing value over. The result is valid exactly as long as
 *   the owned frame is alive, which is the caller's to guarantee - and it is the SAME shape the engine compiles, so a
 *   backend needs no second path (see RenderFrameExecutor::executeFrame).
 * - WHAT IT IS NOT: a command buffer, a serialised format, or a second way to compile. Building one is the caller's
 *   (or an offline producer's) work; the engine keeps compiling borrowed frames, because that is the cheap path and
 *   paying reference-count churn per frame is what the borrowed form exists to avoid.
 * - WHY THERE IS NO `RenderEngine` ENTRY. An owned frame needs owning handles, and an engine's frame is built from
 *   values the HOST owns (its passes, targets, cameras, programs) - the party that can hand over owning handles is
 *   the one that already has them. An engine-built owned frame would have to retain a second copy of every handle
 *   per compile, which is exactly the per-frame cost the borrowed form avoids, and it would be a second compile
 *   path over the same slots. A RECORDING feature (which wants frames after the host let go) is a different design
 *   and starts from its own producer, not from this value.
 * - SERIALISATION is likewise not here: a format needs a consumer (a file, a wire, a replay), and none exists -
 *   the value is what such a consumer would serialise.
 */
class OwnedFrame {
  public:
    /** @brief The passes of this frame, in the order they were announced (see FrameDescription::Pass). */
    std::vector<OwnedPass> passes;

    /**
     * @brief The borrowed frame value this owned frame describes.
     *
     * @details
     * - Every pointer in the result addresses storage this frame holds, so the result is valid while this frame is
     *   alive and must not outlive it. The command collections are shared, not copied (both forms use the same
     *   `shared_ptr`), and a pass with no draw stays an entry with no draw - an empty scope and an
     *   absent one remain different facts.
     * - Input declarations are RESOLVED here the way the engine resolves them: a produced image keeps its target,
     *   attachment and kind; an imported texture carries the revision its upload is built from and its declared
     *   sampler state.
     *
     * @return The frame to hand to RenderFrameExecutor::executeFrame.
     */
    [[nodiscard]] FrameDescription borrowed() const
    {
        FrameDescription frame;
        frame.passes.reserve(passes.size());
        for (const OwnedPass& owned : passes) {
            FrameDescription::Pass entry;
            entry.pass  = owned.pass.get();
            entry.order = owned.order;
            entry.inputs.reserve(owned.inputs.size());
            for (const ImageInput& input : owned.inputs) {
                switch (input.kind()) {
                case ImageInput::Kind::Image:
                    if (const ImageRef* image = input.image()) {
                        entry.inputs.push_back(ImageSource::producedImage(image->target(), image->attachment(), image->kind() == ImageRef::Kind::Depth));
                    }
                    else {
                        entry.inputs.emplace_back();
                    }
                    break;
                case ImageInput::Kind::Target: entry.inputs.push_back(ImageSource::producedTarget(input.target())); break;
                case ImageInput::Kind::Texture:
                    if (const Texture* texture = input.texture()) {
                        entry.inputs.push_back(ImageSource::imported(texture, input.sampler()));
                    }
                    else {
                        entry.inputs.emplace_back();
                    }
                    break;
                case ImageInput::Kind::Name: // a name lives in the engine's registry; see OwnedPass
                case ImageInput::Kind::None: entry.inputs.emplace_back(); break;
                }
            }
            if (owned.draw.has_value()) {
                entry.draw = borrow(*owned.draw);
            }
            frame.passes.push_back(std::move(entry));
        }
        return frame;
    }

  private:
    /** @brief Borrows one owned pass description (see borrowed). */
    [[nodiscard]] static PassDraw borrow(const OwnedPassDraw& owned)
    {
        PassDraw out;
        out.target                    = owned.target.get();
        out.viewport                  = owned.viewport;
        out.depth_range               = owned.depth_range;
        out.attachment_policy         = owned.attachment_policy;
        out.state                     = owned.state;
        out.selection                 = owned.selection;
        out.program_override_description = owned.program_override_description;
        out.packets.reserve(owned.packets.size());
        for (const OwnedDrawPacket& draw : owned.packets) {
            DrawPacket borrowed_draw;
            borrowed_draw.kind                = draw.kind;
            borrowed_draw.view                = draw.view;
            borrowed_draw.commands            = draw.commands;
            borrowed_draw.source              = draw.source.get();
            borrowed_draw.program_description = draw.program_description;
            borrowed_draw.light_values        = draw.light_values;
            out.packets.push_back(std::move(borrowed_draw));
        }
        return out;
    }
};

VN_GRAPHICS_NS_END
