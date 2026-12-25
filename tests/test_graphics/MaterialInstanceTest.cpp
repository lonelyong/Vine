/**
 * @brief MaterialInstance: the sparse overlay over an asset (graphics-material.md 2.2/2.3, F2/F10, T1).
 *
 * What these cases pin is the part a host cannot see from the outside: that an instance's values are the
 * parent's EXCEPT the items it states, that its revision is a composite of the two (so an asset edit reaches
 * every instance without anybody walking the instances), and that the transparency classification reads the
 * resolved mode rather than the kind of object it was handed.
 */

#include <gtest/gtest.h>

#include <vine/graphics/Material.hpp>
#include <vine/graphics/MaterialBinding.hpp>
#include <vine/graphics/MaterialInstance.hpp>
#include <vine/graphics/DrawItem.hpp>

using namespace vn::graphics;
using vn::sptr;

namespace
{

/**
 * @brief A material with every value stated, so "inherited" and "overridden" are distinguishable.
 */
sptr<Material> makeStatedMaterial()
{
    auto material = vn::make_shared<Material>();
    material->setBaseColor(vn::Colorf(0.25f, 0.5f, 0.75f, 1.0f));
    material->setEmissive(vn::Colorf(0.1f, 0.2f, 0.3f, 0.5f));
    material->setMetallic(0.75f);
    material->setRoughness(0.125f);
    material->setOcclusion(0.5f);
    material->setAlphaMode(AlphaMode::Opaque);
    material->setAlphaCutoff(0.25f);
    return material;
}

} // namespace

TEST(MaterialInstanceTest, AnInstanceInheritsWhatItDoesNotState)
{
    // T1: the parent's hue with the instance's roughness - one object, both facts, and no copy of the asset.
    const sptr<Material> asset    = makeStatedMaterial();
    auto                          instance = vn::make_shared<MaterialInstance>(asset);
    instance->setRoughness(0.9f);

    EXPECT_EQ(instance->resolved().roughness, 0.9f) << "the stated item is the instance's";
    EXPECT_EQ(instance->resolved().base_color, asset->resolved().base_color) << "everything else follows the asset";
    EXPECT_EQ(instance->resolved().emissive, asset->resolved().emissive);
    EXPECT_EQ(instance->resolved().metallic, asset->resolved().metallic);
    EXPECT_EQ(instance->resolved().occlusion, asset->resolved().occlusion);
    EXPECT_EQ(instance->resolved().alpha_mode, asset->resolved().alpha_mode);
    EXPECT_EQ(instance->resolved().alpha_cutoff, asset->resolved().alpha_cutoff);
    EXPECT_EQ(instance->overrideMask(), MaterialParameterMask(static_cast<std::uint32_t>(MaterialParameterId::Roughness))) << "exactly one item is stated";
}

TEST(MaterialInstanceTest, ABindingHandsOutItsInstanceAndAssetWithTheSameOwnerLifetime)
{
    sptr<Material>              asset    = makeStatedMaterial();
    auto                        instance = vn::make_shared<MaterialInstance>(asset);
    const MaterialBinding       bound(instance);

    sptr<MaterialInstance> held_instance = bound.instance();
    sptr<Material>         held_asset    = bound.asset();
    ASSERT_NE(held_instance, nullptr);
    EXPECT_EQ(held_instance.get(), instance.get());
    EXPECT_EQ(held_asset.get(), asset.get()) << "both accessors answer an owning handle, not one borrowed and one owned";

    instance.reset();
    asset.reset();
    EXPECT_NE(held_instance, nullptr) << "the handle keeps the instance alive after the binding's own owners went";
    EXPECT_NE(held_asset, nullptr);
}

TEST(MaterialInstanceTest, EditingTheAssetReachesEveryInstanceThatDoesNotOverrideTheItem)
{
    // R1/P3: the resolution cache is keyed on (parent revision, own revision), so an asset edit invalidates
    // every instance's cache WITHOUT the asset knowing which instances exist.
    const sptr<Material> asset    = makeStatedMaterial();
    auto                          stated   = vn::make_shared<MaterialInstance>(asset);
    auto                          follower = vn::make_shared<MaterialInstance>(asset);
    stated->setBaseColor(vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f));

    const std::uint64_t follower_before = follower->revision();
    const std::uint64_t stated_before   = stated->revision();
    EXPECT_EQ(follower->resolved().base_color, asset->resolved().base_color);

    asset->setBaseColor(vn::Colorf(0.0f, 1.0f, 0.0f, 1.0f));

    EXPECT_EQ(follower->resolved().base_color, asset->resolved().base_color) << "the unoverridden item follows the asset";
    EXPECT_EQ(stated->resolved().base_color, vn::Colorf(1.0f, 0.0f, 0.0f, 1.0f)) << "the overridden item does not";
    EXPECT_NE(follower->revision(), follower_before) << "the composite revision moved with the asset";
    EXPECT_NE(stated->revision(), stated_before) << "and it moves for an instance whose item is overridden too: "
                                                    "the resolved bytes are cached under one number";
}

TEST(MaterialInstanceTest, ClearingAnOverrideInheritsAgain)
{
    const sptr<Material> asset    = makeStatedMaterial();
    auto                          instance = vn::make_shared<MaterialInstance>(asset);
    instance->setMetallic(1.0f);
    ASSERT_EQ(instance->resolved().metallic, 1.0f);

    const std::uint64_t before = instance->revision();
    instance->clearOverride(MaterialParameterId::Metallic);

    EXPECT_EQ(instance->resolved().metallic, asset->resolved().metallic) << "cleared: the asset's value applies";
    EXPECT_TRUE(instance->overrideMask().empty());
    EXPECT_NE(instance->revision(), before) << "clearing a stated item is an edit of the instance";

    // Clearing what is not overridden is not an edit (the same rule the setters follow).
    const std::uint64_t quiet = instance->revision();
    instance->clearOverride(MaterialParameterId::Metallic);
    EXPECT_EQ(instance->revision(), quiet);
}

TEST(MaterialInstanceTest, ATextureSlotIsOneItem)
{
    // A slot is (map, read state): stating one must take BOTH from the instance, or a swapped map would be
    // filtered with the asset's sampler.
    const sptr<Material> asset     = makeStatedMaterial();
    auto                          asset_map = vn::make_shared<Texture2D>(4, 4, vn::imaging::PixelFormat::Rgba8Unorm);
    vn::graphics::Sampler         asset_sampler;
    asset_sampler.address_u = vn::graphics::Sampler::AddressMode::Repeat;
    asset->setTexture(TextureSlot::Normal, asset_map, asset_sampler);

    auto instance = vn::make_shared<MaterialInstance>(asset);
    EXPECT_EQ(instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture, asset_map.get()) << "an absent override inherits";

    auto                  own_map = vn::make_shared<Texture2D>(4, 4, vn::imaging::PixelFormat::Rgba8Unorm);
    vn::graphics::Sampler own_sampler;
    own_sampler.address_u = vn::graphics::Sampler::AddressMode::ClampToEdge;
    instance->setTexture(TextureSlot::Normal, own_map, own_sampler);

    ASSERT_EQ(instance->overrideMask(), MaterialParameterMask(static_cast<std::uint32_t>(MaterialParameterId::NormalTexture)));
    EXPECT_EQ(instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture, own_map.get()) << "the map AND the state are the "
                                                                        "instance's";
    EXPECT_EQ(instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].sampler.address_u, vn::graphics::Sampler::AddressMode::ClampToEdge);

    // A NULL texture still STATES the slot: that is how an instance removes a map its asset carries.
    instance->setTexture(TextureSlot::Normal, nullptr);
    EXPECT_FALSE((instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture != nullptr));
    EXPECT_EQ(instance->overrideMask(), MaterialParameterMask(static_cast<std::uint32_t>(MaterialParameterId::NormalTexture)));

    instance->clearOverride(MaterialParameterId::NormalTexture);
    EXPECT_TRUE((instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture != nullptr)) << "cleared: the asset's whole slot is back";
    EXPECT_EQ(instance->resolved().textures[static_cast<std::size_t>(TextureSlot::Normal)].texture, asset_map.get());
}

TEST(MaterialInstanceTest, TheTransparencySortReadsTheResolvedMode)
{
    // 2.7 / C4: Blend is transparent whatever the opacity, Mask is opaque to the sort whatever the opacity, and
    // everything else is transparent exactly when the drawable's opacity says so. An instance must classify by
    // the mode it RESOLVES, not by having no asset of its own.
    const sptr<Material> asset    = makeStatedMaterial();
    auto                          instance = vn::make_shared<MaterialInstance>(asset);

    DrawItem command(vn::sptr<Geometry>(), instance, vn::math::Mat4d{});
    command.opacity = 1.0f;
    EXPECT_FALSE(command.isTransparent()) << "an opaque instance at full opacity is opaque";

    instance->setAlphaMode(AlphaMode::Blend);
    EXPECT_TRUE(command.isTransparent()) << "Blend is transparent by its mode alone";

    instance->setAlphaMode(AlphaMode::Mask);
    command.opacity = 0.25f;
    EXPECT_FALSE(command.isTransparent()) << "Mask never enters the transparent queue: its alpha cuts, so a "
                                             "masked leaf still occludes itself";

    instance->clearOverride(MaterialParameterId::AlphaMode);
    EXPECT_TRUE(command.isTransparent()) << "the asset says Opaque, so the opacity decides again";

    command.material = nullptr;
    EXPECT_TRUE(command.isTransparent()) << "the engine's default material is opaque: opacity decides";
}

TEST(MaterialInstanceTest, MapScalarsAndTwoSidednessOverrideAsItems)
{
    const sptr<Material> asset = makeStatedMaterial();
    asset->setNormalScale(0.5f);
    asset->setOcclusionStrength(0.25f);
    asset->setDoubleSided(false);
    auto instance = vn::make_shared<MaterialInstance>(asset);

    EXPECT_FLOAT_EQ(instance->resolved().normal_scale, 0.5f);
    EXPECT_FLOAT_EQ(instance->resolved().occlusion_strength, 0.25f);
    ASSERT_TRUE(instance->resolved().double_sided.has_value());
    EXPECT_FALSE(*instance->resolved().double_sided);

    instance->setNormalScale(1.5f);
    instance->setOcclusionStrength(2.0f);
    instance->setDoubleSided(true);
    EXPECT_FLOAT_EQ(instance->resolved().normal_scale, 1.5f);
    EXPECT_FLOAT_EQ(instance->resolved().occlusion_strength, 2.0f);
    ASSERT_TRUE(instance->resolved().double_sided.has_value());
    EXPECT_TRUE(*instance->resolved().double_sided);
    EXPECT_EQ(instance->overrideMask(),
              MaterialParameterMask(static_cast<std::uint32_t>(MaterialParameterId::NormalScale)
                                   | static_cast<std::uint32_t>(MaterialParameterId::OcclusionStrength)
                                   | static_cast<std::uint32_t>(MaterialParameterId::DoubleSided)));

    const DrawItem live(vn::sptr<Geometry>(), instance, vn::math::Mat4d{});
    ASSERT_TRUE(live.authored_state.cullMode.has_value());
    EXPECT_EQ(*live.authored_state.cullMode, CullMode::None) << "the instance's two-sided override reaches the draw";

    instance->clearOverride(MaterialParameterId::DoubleSided);
    ASSERT_TRUE(instance->resolved().double_sided.has_value());
    EXPECT_FALSE(*instance->resolved().double_sided) << "clearing restores the asset's statement";

    DrawItem published(vn::sptr<Geometry>(), MaterialBinding{}, vn::math::Mat4d{});
    published.material             = instance;
    published.material_description = instance->description();
    published.applyMaterialSides();
    ASSERT_TRUE(published.authored_state.cullMode.has_value());
    EXPECT_EQ(*published.authored_state.cullMode, CullMode::Back)
        << "the resolved asset statement reaches the published draw";
}

TEST(MaterialInstanceTest, ASwapOfParentIsAnEdit)
{
    const sptr<Material> first  = makeStatedMaterial();
    const sptr<Material> second = makeStatedMaterial();
    second->setRoughness(0.875f);

    auto instance = vn::make_shared<MaterialInstance>(first);
    ASSERT_EQ(instance->resolved().roughness, first->resolved().roughness);
    const std::uint64_t before = instance->revision();

    instance->setParent(second);
    EXPECT_EQ(instance->resolved().roughness, 0.875f) << "the unoverridden items follow the new asset";
    EXPECT_NE(instance->revision(), before) << "pointing at another asset changes the resolved values";
}
