#include <vine/graphics/StateNode.hpp>

#include <vector>

#include <vine/graphics/Geometry.hpp>
#include <vine/graphics/ShaderProgram.hpp>

VN_GRAPHICS_NS_BEGIN

VN_OBJECT_META_IMPL(StateNode, Group);

StateNode::StateNode() = default;

StateNode::~StateNode() = default;

void StateNode::setDepth(const DepthState& state)
{
    if (state_.depth.has_value() && *state_.depth == state) {
        return;
    }
    state_.depth = state;
    announceContentChange();
}

void StateNode::clearDepth()
{
    if (!state_.depth.has_value()) {
        return;
    }
    state_.depth.reset();
    announceContentChange();
}

std::optional<DepthState> StateNode::depth() const
{
    return state_.depth;
}

void StateNode::setCullMode(CullMode mode)
{
    if (state_.cullMode.has_value() && *state_.cullMode == mode) {
        return;
    }
    state_.cullMode = mode;
    announceContentChange();
}

void StateNode::clearCullMode()
{
    if (!state_.cullMode.has_value()) {
        return;
    }
    state_.cullMode.reset();
    announceContentChange();
}

std::optional<CullMode> StateNode::cullMode() const
{
    return state_.cullMode;
}

void StateNode::setBlend(const BlendState& state)
{
    if (state_.blend.has_value() && *state_.blend == state) {
        return;
    }
    state_.blend = state;
    announceContentChange();
}

void StateNode::clearBlend()
{
    if (!state_.blend.has_value()) {
        return;
    }
    state_.blend.reset();
    announceContentChange();
}

std::optional<BlendState> StateNode::blend() const
{
    return state_.blend;
}

void StateNode::setPolygonMode(PolygonMode mode)
{
    if (state_.polygonMode.has_value() && *state_.polygonMode == mode) {
        return;
    }
    state_.polygonMode = mode;
    announceContentChange();
}

void StateNode::clearPolygonMode()
{
    if (!state_.polygonMode.has_value()) {
        return;
    }
    state_.polygonMode.reset();
    announceContentChange();
}

std::optional<PolygonMode> StateNode::polygonMode() const
{
    return state_.polygonMode;
}

void StateNode::setPolygonOffset(const PolygonOffset& offset)
{
    if (state_.polygonOffset.has_value() && *state_.polygonOffset == offset) {
        return;
    }
    state_.polygonOffset = offset;
    announceContentChange();
}

void StateNode::clearPolygonOffset()
{
    if (!state_.polygonOffset.has_value()) {
        return;
    }
    state_.polygonOffset.reset();
    announceContentChange();
}

std::optional<PolygonOffset> StateNode::polygonOffset() const
{
    return state_.polygonOffset;
}

void StateNode::setPointSize(float size)
{
    if (state_.pointSize.has_value() && *state_.pointSize == size) {
        return;
    }
    state_.pointSize = size;
    announceContentChange();
}

void StateNode::clearPointSize()
{
    if (!state_.pointSize.has_value()) {
        return;
    }
    state_.pointSize.reset();
    announceContentChange();
}

std::optional<float> StateNode::pointSize() const
{
    return state_.pointSize;
}

void StateNode::setLineWidth(float width)
{
    if (state_.lineWidth.has_value() && *state_.lineWidth == width) {
        return;
    }
    state_.lineWidth = width;
    announceContentChange();
}

void StateNode::clearLineWidth()
{
    if (!state_.lineWidth.has_value()) {
        return;
    }
    state_.lineWidth.reset();
    announceContentChange();
}

std::optional<float> StateNode::lineWidth() const
{
    return state_.lineWidth;
}

const RenderState& StateNode::renderState() const
{
    return state_;
}

bool StateNode::hasRenderState() const
{
    return !state_.empty();
}

void StateNode::clearRenderState()
{
    if (state_.empty()) {
        return;
    }
    state_ = RenderState();
    announceContentChange();
}

void StateNode::setProgram(sptr<ShaderProgram> program)
{
    if (program_.get() == program.get()) {
        return;
    }
    program_ = std::move(program);
    announceContentChange();
}

void StateNode::clearProgram()
{
    if (program_ == nullptr) {
        return;
    }
    program_.reset();
    announceContentChange();
}

sptr<ShaderProgram> StateNode::program() const
{
    return program_;
}

void StateNode::setMaterial(MaterialBinding material)
{
    if (material_ == material) {
        return;
    }
    material_ = std::move(material);
    announceContentChange();
}

void StateNode::clearMaterial()
{
    if (material_.empty()) {
        return;
    }
    material_ = {};
    announceContentChange();
}

MaterialBinding StateNode::material() const
{
    return material_;
}

RenderState collectRenderState(rptr<const Node> node)
{
    RenderState result;

    // Walk from the leaf up to the root, then apply root-to-leaf so that a
    // deeper node overrides a shallower one for the same item.
    std::vector<const Node*> chain;
    for (const Node* current = node; current != nullptr; current = current->parent()) {
        chain.push_back(current);
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (const auto* state_node = obj_cast<StateNode>(*it)) {
            result.merge(state_node->renderState());
        }
    }
    return result;
}

ResolvedRenderState effectiveRenderState(rptr<const Node> node)
{
    return applyStateDefaults(collectRenderState(node));
}

sptr<ShaderProgram> effectiveProgram(rptr<const Node> node)
{
    // A leaf Geometry's own program wins; otherwise the nearest ancestor
    // StateNode program applies (deeper beats shallower); otherwise the
    // engine default (null) is used.
    if (node == nullptr) {
        return sptr<ShaderProgram>();
    }
    // The LEAF's own word is the first PRIMITIVE's, then the GEOMETRY's default (see Primitive.hpp): this
    // helper answers "what would this node's single draw use", which is the question a host asks about a leaf
    // it built itself. A geometry whose draws state different programs has no single answer - a caller that
    // means a specific draw reads `DrawItem::program`, which the collection already resolved per primitive.
    if (const auto* geometry = obj_cast<Geometry>(node)) {
        if (const Primitive* draw = geometry->primitive(0); draw != nullptr && draw->program != nullptr) {
            return draw->program;
        }
        if (sptr<ShaderProgram> own = geometry->program()) {
            return own;
        }
    }
    for (const Node* current = node->parent(); current != nullptr; current = current->parent()) {
        if (const auto* state_node = obj_cast<StateNode>(current)) {
            if (sptr<ShaderProgram> ancestor = state_node->program()) {
                return ancestor;
            }
        }
    }
    return sptr<ShaderProgram>();
}

MaterialBinding effectiveMaterial(rptr<const Node> node)
{
    // A leaf Geometry's own material wins; otherwise the nearest ancestor StateNode material applies; otherwise
    // the engine default (empty). Deliberately the SAME shape as effectiveProgram() above: both are
    // single-valued overrides that replace the shading, as opposed to the render-state items, which fold
    // item by item.
    if (node == nullptr) {
        return {};
    }
    // Same rule as effectiveProgram: the first primitive's own material, then the geometry's default.
    if (const auto* geometry = obj_cast<Geometry>(node)) {
        if (const Primitive* draw = geometry->primitive(0); draw != nullptr && !draw->material.empty()) {
            return draw->material;
        }
        if (MaterialBinding own = geometry->material(); !own.empty()) {
            return own;
        }
    }
    for (const Node* current = node->parent(); current != nullptr; current = current->parent()) {
        if (const auto* state_node = obj_cast<StateNode>(current)) {
            if (MaterialBinding ancestor = state_node->material(); !ancestor.empty()) {
                return ancestor;
            }
        }
    }
    return {};
}

VN_GRAPHICS_NS_END
