#include "ModelPayloads.hpp"

namespace meshstudio
{

// The payload metadata is defined here once: Type::obtain() answers every copy after the first with the descriptor
// already registered, so a second definition would not throw any more - but a second copy of the code is still needless.
VN_OBJECT_META_IMPL(MeshPayload, vn::Object)
VN_OBJECT_META_IMPL(MeshFilePayload, vn::Object)
VN_OBJECT_META_IMPL(LoadedModelPayload, vn::Object)

} // namespace meshstudio
