#pragma once
#include "graphics_global.hpp"

#include <cstdint>

#include <vine/math/Vector2.hpp>
#include <vine/Ptr.hpp>
#include <vine/windowing/windowing_global.hpp>

#include "Picker.hpp"

VN_WINDOWING_NS_BEGIN
struct KeyEvent;
struct MouseEvent;
struct ScrollEvent;
VN_WINDOWING_NS_END

VN_GRAPHICS_NS_BEGIN

class Camera;
class Scene;

/**
 * @brief What a tool may READ while it is activated: answered live by the view that activated it.
 *
 * @details
 * - LIVE, NOT A SNAPSHOT (`N7`): this is an interface the owning view implements, so every call sees the camera,
 *   scene and size as they are now. A stored copy would be one more thing to keep in step with a resize or a
 *   rebuild, and the round-trip that refreshes it is exactly where a pick aims one frame off.
 * - FIVE QUERIES, FOUR FACTS: the camera (to build rays - READING only, because the viewpoint stays navigation's,
 *   `graphics-navigation.md` §2.1), the scene (PRESENTATION only - the document belongs to the owner, `G13`), the
 *   pixel extent, and the picture the user is looking at - plus `picker()`, those four turned into the one pointer
 *   query. THE DERIVATION IS THIS CLASS'S, NOT AN IMPLEMENTATION'S: a context overrides the four facts and inherits
 *   `picker()`, so no two contexts can turn one picture into two answers (`G1`). The four facts are exposed because a
 *   tool needs them for its OWN geometry (a handle kept a constant size ON SCREEN needs its distance to the camera)
 *   and because a tool that builds its own `Picker` must be able to state all four - otherwise that second picker
 *   silently aims with a different picture (`G4`). A tool that needs anything else (snap settings, the selection, a
 *   command) is given it by its owner when it is created: the protocol invents no product vocabulary.
 * - THE EXTENT IS THE EVENTS' UNIT: it is the same number `CameraManipulator::onResize` was told, so a pick and the
 *   camera answer about one picture. The framework neither knows nor converts a device pixel ratio here - a host
 *   whose events are logical pixels states logical pixels.
 *
 * @note
 * - A tool may change VIEW-OWNED presentation while it runs (an overlay, a preview transform); it must not change a
 *   content node's geometry, material or topology, and it reaches the document through its owner (`G13`).
 */
class VN_GRAPHICS_API ToolContext {
  public:
    /** @brief Destroys the context (implemented by the view that activated the tool). */
    virtual ~ToolContext();

  public:
    /**
     * @brief Gets the camera of the view that activated the tool (borrowed; null when it has none).
     *
     * @return The camera of the view that activated the tool (borrowed; null when it has none).
     */
    virtual rptr<Camera> camera() const = 0;

    /**
     * @brief Gets the scene drawn by the view that activated the tool (borrowed; null when it has none).
     *
     * @return The scene drawn by the view that activated the tool (borrowed; null when it has none).
     */
    virtual rptr<Scene> scene() const = 0;

    /** @brief Gets the pixel extent the pointer's coordinates are expressed in - across (x) and down (y); 0 when
      *
      * @return The pixel extent the pointer's coordinates are expressed in - across (x) and down (y); 0 when nothing was sized yet.
     *         nothing was sized yet. */
    virtual vn::math::Vec2i pixelExtent() const = 0;

    /**
     * @brief Gets the picture the user is looking at, when it is not the live camera (empty while it is).
     *
     * @details
     * - `picker()` already aims with it. It is a query of its own because it is a VIEW fact a tool may need without
     *   picking (a handle whose size is constant ON SCREEN), and because a tool that builds its own `Picker` must be
     *   able to state this fact too - the alternative is a second picker that aims with a picture nobody saw.
     *
     * @return The presented snapshot (borrowed: the view owns it, and it is valid for the activation); its `present`
     *         flag is false when pointer queries use the live camera.
     */
    virtual const CameraSnapshot& presentedCamera() const = 0;

    /**
     * @brief Answers a picker built from this context's four facts - valid for the call that asked.
     *
     * @details
     * - THE DERIVATION LIVES HERE (`G1` `G4`): a context states its camera, scene, extent and presented picture, and
     *   this one expression turns them into the pointer query. An implementation therefore cannot aim with a picture
     *   nobody saw or a second extent - the two facts that would let a context and its caller disagree about what a
     *   pixel sampled.
     *
     * @return A picker over the four facts above, borrowing them for the call.
     */
    Picker picker() const
    {
        return Picker(camera(), scene(), pixelExtent(), presentedCamera());
    }
};

/**
 * @brief What a gesture MEANS: an activation, exactly one commit or cancel, and a claim that decides the owner.
 *
 * @details
 * - A TOOL IS AN ACTIVATION, NOT A MODE (`G1` `G12`): `onActivate` / `onDeactivate` bracket the lifetime, one gesture
 *   runs inside it (`onPress` / `onMove` / `onRelease`), and `onCancel` ends a gesture that produced nothing. The
 *   owner that created the tool supplies its result channel (a callback, a signal) and its redraw; the protocol has
 *   no result type, so a triangle set, a point, a rectangle or a transform all fit the same vocabulary.
 * - THE PRESS IS ARBITRATED PER GESTURE (`G4` `G10`): `onPress` answers a #Claim for THIS press, button included -
 *   #Claim::OnPress captures the rest of the gesture (a real drag), #Claim::OnRelease arms a click that the router
 *   turns into navigation's drag the moment it travels beyond the slop, and #Claim::None leaves the press to
 *   navigation. A static policy cannot express "click selects, drag orbits", which is the shape every CAD tool has.
 * - ONE TERMINAL, ALWAYS (`G3`): every gesture ends in exactly one `onRelease` (the commit) or `onCancel(reason)`.
 *   `onRelease` only STATES the result - it runs no document edit, because a commit ends the gesture before its
 *   command runs (the owner may run an asynchronous one).
 * - NAVIGATION IS NOT A TOOL (`G8`): `CameraManipulator` is a result-less standing interpretation of a drag whose
 *   viewpoint vocabulary (`Mode` / `DragAction`) a tool has no use for. The router holds one tool and one fallback,
 *   so a view with no tool navigates exactly as it did before.
 * - NOTHING HERE IS A SELECTION, A DOCUMENT OR AN UNDO ENTRY (`C7`, `graphics-scene.md` §2.6): the tool reports, the
 *   owner decides and the command applies.
 * - ONE ACTIVATION BELONGS TO ONE VIEW (`1.3`): a tool instance is activated on one view at a time, and the
 *   `ToolContext` it is handed is that view's. Two views activating the same object would leave it reading one
 *   view's camera while the other's router calls it; the trigger to change that is a tool that must span panes.
 *
 * @warning
 * - A DESTRUCTOR NEVER REPORTS A TERMINAL. The tool is BORROWED by the router (`rptr`), and the owner deactivates
 *   it while every participant is still whole; a destroyed view or router calls no tool method (`R4`), so an owner
 *   whose tool holds a preview must drop it in `onDeactivate` (or before destroying the view), never in the tool's
 *   destructor on the view's behalf.
 * - A TOOL THAT STORES THE CONTEXT MUST CLEAR IT IN `onDeactivate`: the context belongs to the view and is valid only
 *   for the activation (`N7`), so a pointer kept past it is the one dangling reference this protocol can hand out.
 * - `onCancel` MUST NOT MUTATE the document: it is the one call that guarantees nothing happened.
 *
 * @note
 * - HOVER ARRIVES ON `onMove` as a button-less `MouseEvent` while no pointer button is down (`2.10`): there is no
 *   hover state, no terminal and no second event type. A tool that picks on every hover pays a scene query per move -
 *   that cost is its own choice.
 * - `onMove` IS THE ONE PURE GESTURE CALL while `onScroll` / `onKey` have defaults: a move belongs to every gesture (a
 *   tool that forgot it would silently never see its own drag), whereas a wheel step or a key is a feature a tool may
 *   simply not have.
 * - MODIFIERS ARE THE TOOL'S VOCABULARY (`2.8`): the router interprets none of them; an unconsumed Escape is the one
 *   key it acts on, because it terminates the gesture the router is holding.
 */
class VN_GRAPHICS_API Tool {
  public:
    /**
     * @brief Which handler owns the press this `onPress` was asked about.
     *
     * @details
     * - The answer is about ONE press of ONE button: a tool that claims a button it does not handle takes that
     *   button's drag away from navigation, so a click-like tool claims only what it means.
     */
    enum class Claim : std::uint8_t
    {
        None,      ///< Navigation's press: the tool saw it and declined it.
        OnPress,   ///< Capture now: every move and the release are the tool's (a real drag gesture).
        OnRelease, ///< Provisional: a release within the slop is the tool's click; a travel beyond it is navigation's.
    };

    /**
     * @brief Why a gesture ended without committing.
     *
     * @details
     * - The reason is the caller's answer to "what happened", and every one of them means the same thing to the
     *   document: nothing did.
     */
    enum class CancelReason : std::uint8_t
    {
        Abandoned,      ///< A release-claimed press travelled beyond the slop, so the gesture became navigation's.
        Escape,         ///< The user pressed Escape.
        FocusLost,      ///< The surface lost focus, so the release may never arrive.
        Replaced,       ///< Another tool was activated on the same view.
        Deactivated,    ///< The owner deactivated this tool while a gesture was running.
        ContentChanged, ///< The content the gesture addressed was replaced.
    };

  public:
    /** @brief Destroys the tool; the owner deactivates it first (`R4`). */
    virtual ~Tool();

  public:
    /**
     * @brief Starts the activation: the context is live for its whole length.
     *
     * @details
     * - Called once per activation, before any event of that activation. Store the context (or read from it on
     *   demand); it stays alive until `onDeactivate`.
     *
     * @param context Live queries answered by the view that activated this tool (borrowed; `N7`).
     */
    virtual void onActivate(ToolContext& context) = 0;

    /** @brief Ends the activation: report it once, after any running gesture was cancelled (`C5`). */
    virtual void onDeactivate() = 0;

    /**
     * @brief Sees a press and answers who owns it - the arbitration that decides the rest of the gesture.
     *
     * @details
     * - Called only while no gesture is captured, and only for a real press (a button is named; a button-less move
     *   is hover, see `onMove`). It must not mutate anything: under #Claim::OnRelease the press can still become a
     *   navigation drag, so anything done here would be done for a gesture the tool never owned (`P2`).
     *
     * @param event The press, with its button, position and modifiers.
     * @return Who owns this press (see #Claim).
     */
    virtual Claim onPress(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Sees a move: the drag's motion while the gesture is captured, or hover while none is.
     *
     * @details
     * - A gesture captured with #Claim::OnPress receives every move. A press claimed with #Claim::OnRelease receives
     *   NONE of them: the router decides from travel alone whether that press was a click, so the tool never sees a
     *   motion it does not own.
     * - With no gesture captured the same call is HOVER (the event names no button): it must not mutate the
     *   document and cannot end anything.
     *
     * @param event The move, with its position, deltas and modifiers (its button is MouseButton::None).
     */
    virtual void onMove(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Commits the gesture: the one terminal call that reports a result.
     *
     * @details
     * - It only STATES the result (the hit, the anchor, the transform); the owner runs the command, which may be
     *   asynchronous, so a document edit never overlaps the gesture (`R10`).
     *
     * @param event The release, with its position and modifiers.
     */
    virtual void onRelease(const vn::windowing::MouseEvent& event) = 0;

    /**
     * @brief Sees a wheel step (optional).
     *
     * @details
     * - A captured gesture receives the wheel and navigation does not, because the gesture has one owner. A tool that
     *   ignores it means no zoom during that gesture.
     *
     * @param event The scroll step.
     */
    virtual void onScroll(const vn::windowing::ScrollEvent& event)
    {
        (void)event;
    }

    /**
     * @brief Sees a key before the router interprets it (optional).
     *
     * @details
     * - An unconsumed Escape cancels a running gesture; a tool that uses Escape for a step of its own answers true
     *   and keeps going. Everything else is forwarded to the fallback manipulator unchanged.
     *
     * @param event The key event.
     * @return true when the tool consumed the key (the router then does nothing with it).
     */
    virtual bool onKey(const vn::windowing::KeyEvent& event)
    {
        (void)event;
        return false;
    }

    /**
     * @brief Ends a gesture that produced nothing: the other terminal call, and the only one that may not mutate.
     *
     * @details
     * - Called for every running gesture that does not reach `onRelease` (see #CancelReason), including one the
     *   router abandons when a release-claimed press becomes a drag. It must leave the view as it found it: drop the
     *   preview, the anchor or the draft, and change no document.
     *
     * @param reason Why the gesture ended (see #CancelReason).
     */
    virtual void onCancel(CancelReason reason) = 0;
};

VN_GRAPHICS_NS_END
