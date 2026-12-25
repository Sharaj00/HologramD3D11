#include "assets.h"
#include "ufbx.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <variant>

using namespace DirectX;

namespace {
std::string_view view(ufbx_string value) { return {value.data, value.length}; }

XMFLOAT3 vec(ufbx_vec3 value)
{
    for (const auto x : {value.x, value.y, value.z})
        require(std::isfinite(x) && std::abs(x) <= 1e9, "Invalid imported vector.");
    return {float(value.x), float(value.y), float(value.z)};
}

XMFLOAT4X4 matrix(const ufbx_matrix& m)
{
    XMFLOAT4X4 out{};
    for (size_t i = 0; i < 4; ++i) {
        const auto v = vec(m.cols[i]);
        out.m[i][0] = v.x;
        out.m[i][1] = v.y;
        out.m[i][2] = v.z;
    }
    out._44 = 1;
    return out;
}

Transform local(const ufbx_transform& t)
{
    const auto q = XMVectorSet(float(t.rotation.x), float(t.rotation.y), float(t.rotation.z), float(t.rotation.w));
    Transform result{vec(t.translation), {}, vec(t.scale)};
    XMStoreFloat4(&result.rotation, XMQuaternionNormalize(q));
    return result;
}

void weights(Vertex& vertex, const ufbx_mesh& mesh, const ufbx_skin_deformer& skin, unsigned corner)
{
    const auto index = mesh.vertex_indices.data[corner];
    const auto& range = skin.vertices.data[index];
    std::array<unsigned, 4> joints{};
    std::array<float, 4> values{};
    float sum = 0;
    for (unsigned i = 0; i < std::min(range.num_weights, 4u); ++i) {
        const auto& weight = skin.weights.data[range.weight_begin + i];
        joints[i] = weight.cluster_index;
        values[i] = float(weight.weight);
        sum += values[i];
    }
    if (sum <= 0) {
        vertex.joints = {unsigned(skin.clusters.count), 0, 0, 0};
        vertex.weights = {1, 0, 0, 0};
    } else {
        vertex.joints = {joints[0], joints[1], joints[2], joints[3]};
        vertex.weights = {values[0]/sum, values[1]/sum, values[2]/sum, values[3]/sum};
    }
}

int attachSkin(Model& model, const ufbx_node& node, const ufbx_skin_deformer& source, size_t& jointBudget)
{
    require(source.clusters.count && source.clusters.count < MaxJoints,
        "FBX skin joint count is empty or exceeds the per-skin limit.");
    require(source.vertices.count == node.mesh->num_vertices, "FBX skin vertex count does not match the mesh.");
    const auto jointCount = source.clusters.count + 1;
    require(jointCount <= jointBudget, "Model exceeds the total joint binding budget.");
    jointBudget -= jointCount;
    Skin skin;
    skin.joints.reserve(jointCount);
    skin.inverseBind.reserve(jointCount);
    for (const auto* cluster : source.clusters) {
        require(cluster->bone_node != nullptr, "FBX skin has a missing bone binding.");
        skin.joints.push_back(cluster->bone_node->typed_id);
        skin.inverseBind.push_back(matrix(cluster->geometry_to_bone));
    }
    skin.joints.push_back(node.typed_id);
    skin.inverseBind.push_back(matrix(ufbx_identity_matrix));
    const auto index = int(model.skins.size());
    model.skins.push_back(std::move(skin));
    return index;
}

void animations(Model& model, const ufbx_scene& scene, Assets& assets)
{
    require(scene.anim_stacks.count <= 64, "FBX animation stack limit exceeded.");
    ufbx_bake_opts options{};
    options.temp_allocator.memory_limit = 64 * MiB;
    options.result_allocator.memory_limit = 64 * MiB;
    options.trim_start_time = true;
    options.resample_rate = 30;
    options.maximum_sample_rate = 120;
    size_t budget = 500'000;
    for (const auto* stack : scene.anim_stacks) {
        assets.cancel();
        require(stack->time_end - stack->time_begin <= 1800, "FBX animation exceeds 30 minutes.");
        ufbx_error error{};
        std::unique_ptr<ufbx_baked_anim, decltype(&ufbx_free_baked_anim)> bake(
            ufbx_bake_anim(&scene, stack->anim, &options, &error), ufbx_free_baked_anim);
        require(bool(bake), "FBX animation could not be baked into local transforms.");
        Clip clip;
        clip.name = wide(view(stack->name));
        if (clip.name.empty()) clip.name = L"Clip " + std::to_wstring(model.clips.size() + 1);
        clip.duration = float(bake->playback_duration);
        for (const auto& node : bake->nodes) {
            require(node.typed_id < model.nodes.size(), "Invalid FBX animation node.");
            const auto track = [&](const auto& keys, Channel channel, auto convert) {
                if (!keys.count) return;
                require(keys.count <= budget, "FBX animation key budget exceeded.");
                budget -= keys.count;
                Track item{node.typed_id, channel, false, {}, {}};
                for (const auto& key : keys) {
                    const float time = std::max(0.f, float(key.time));
                    require(std::isfinite(time), "Invalid FBX keyframe time.");
                    const auto value = convert(key.value);
                    if (!item.times.empty() && time <= item.times.back()) item.values.back() = value;
                    else {
                        item.times.push_back(time);
                        item.values.push_back(value);
                    }
                }
                clip.tracks.push_back(std::move(item));
            };
            const auto convertVec = [](ufbx_vec3 vector) {
                const auto v = vec(vector);
                return XMFLOAT4(v.x, v.y, v.z, 0);
            };
            track(node.translation_keys, Channel::Translation, convertVec);
            track(node.scale_keys, Channel::Scale, convertVec);
            track(node.rotation_keys, Channel::Rotation, [](ufbx_quat q) {
                XMFLOAT4 v;
                XMStoreFloat4(&v, XMQuaternionNormalize(XMVectorSet(float(q.x), float(q.y), float(q.z), float(q.w))));
                return v;
            });
        }
        if (!clip.tracks.empty()) model.clips.push_back(std::move(clip));
    }
}

struct External {
    Assets& assets;
    fs::path materialRoot;
    std::exception_ptr error;
    std::vector<std::uint8_t> material;
};

bool openMaterial(void* arg, ufbx_stream* stream, const char*, size_t, const ufbx_open_file_info* info)
{
    auto& context = *static_cast<External*>(arg);
    try {
        require(info->type == UFBX_OPEN_FILE_OBJ_MTL && info->original_filename.size,
            "Unsupported external OBJ or FBX dependency.");
        const auto source = std::string_view(static_cast<const char*>(info->original_filename.data),
            info->original_filename.size);
        const auto path = context.assets.relative(context.assets.root, wide(source));
        require(lowerExtension(path) == L".mtl", "OBJ material library must have a .mtl extension.");
        context.material = context.assets.file(path);
        context.materialRoot = path.parent_path();
        return ufbx_open_memory_ctx(stream, info->context, context.material.data(), context.material.size(), nullptr, nullptr);
    } catch (...) {
        context.error = std::current_exception();
        return false;
    }
}

ufbx_progress_result progress(void* arg, const ufbx_progress*)
{
    try {
        static_cast<Assets*>(arg)->cancel();
        return UFBX_PROGRESS_CONTINUE;
    } catch (const SupersededLoad&) {
        return UFBX_PROGRESS_CANCEL;
    }
}

struct Materials {
    Model& model;
    Assets& assets;
    fs::path directory;
    using ImageSource = std::variant<const void*, std::string_view>;
    std::unordered_map<ImageSource, int> images;

    void assign(Part& part, const ufbx_material* material)
    {
        part.color = {.55f, .55f, .55f, 1};
        if (!material) return;
        const auto& base = material->pbr.base_color;
        const auto rgb = vec(base.value_vec3);
        const float factor = float(material->pbr.base_factor.value_real);
        part.color = {std::clamp(rgb.x * factor, 0.f, 1.f), std::clamp(rgb.y * factor, 0.f, 1.f),
            std::clamp(rgb.z * factor, 0.f, 1.f), 1};
        const auto& opacityMap = material->pbr.opacity;
        if (opacityMap.has_value && !opacityMap.feature_disabled) {
            part.color.w = std::clamp(float(opacityMap.value_real), 0.f, 1.f);
            if (part.color.w < 1) part.alpha = Alpha::Blend;
        }
        if (material->pbr.roughness.has_value) part.roughness = float(material->pbr.roughness.value_real);
        if (material->pbr.metalness.has_value) part.metallic = float(material->pbr.metalness.value_real);
        assignMap(part.maps[0], base.texture);
        // A diffuse alpha channel may contain a mask for a different effect.
        // Transparency is enabled only by the authored opacity connection/value.
        part.baseAlpha = false;
        auto& opacity = part.maps[size_t(Map::Opacity)];
        if (opacityMap.texture_enabled && !opacityMap.feature_disabled) assignMap(opacity, opacityMap.texture);
        if (opacity.image >= 0) {
            if (opacity.image == part.maps[0].image) {
                // Blender exports an RGBA Alpha connection as a second link
                // to the same image. Sample its alpha exactly once.
                part.baseAlpha = true;
                opacity = {};
            }
            part.alpha = Alpha::Blend;
            part.doubleSided = true;
        }
        const auto& emission = material->pbr.emission_color;
        const auto& level = material->pbr.emission_factor;
        const auto color = vec(emission.value_vec3);
        const float strength = level.has_value ? float(level.value_real) : 1.f;
        if (emission.texture || emission.has_value) {
            part.emissive = emission.has_value ? color : XMFLOAT3(1, 1, 1);
            XMStoreFloat3(&part.emissive, XMLoadFloat3(&part.emissive) * std::clamp(strength, 0.f, 65504.f));
            assignMap(part.maps[size_t(Map::Emissive)], emission.texture);
        }
    }

    void assignMap(Texture& map, const ufbx_texture* texture)
    {
        if (!texture) return;
        require(texture->type == UFBX_TEXTURE_FILE, "Only file textures are supported for OBJ and FBX.");
        const auto filename = view(texture->relative_filename);
        const auto key = texture->content.size ? ImageSource(texture->content.data) : ImageSource(filename);
        const auto [it, inserted] = images.try_emplace(key, int(model.images.size()));
        if (inserted) {
            if (texture->content.size) {
                assets.account(texture->content.size);
                model.images.push_back(assets.image({static_cast<const std::uint8_t*>(texture->content.data),
                    texture->content.size}, &model));
            } else {
                const auto path = assets.relative(directory, wide(filename));
                model.images.push_back(assets.image(assets.file(path), &model));
            }
        }
        map.image = it->second;
        map.addressU = texture->wrap_u == UFBX_WRAP_CLAMP ? 33071 : 10497;
        map.addressV = texture->wrap_v == UFBX_WRAP_CLAMP ? 33071 : 10497;
    }
};

struct Corner {
    std::array<uint32_t, 4> attributes;
    bool operator==(const Corner&) const = default;
};

struct CornerHash {
    size_t operator()(const Corner& corner) const
    {
        size_t hash = 0;
        for (auto index : corner.attributes)
            hash ^= index + 0x9e3779b9u + (hash << 6) + (hash >> 2);
        return hash;
    }
};

void appendMesh(Part& part, const ufbx_mesh& mesh, const ufbx_mesh_part& group,
                const ufbx_skin_deformer* skin, size_t& vertexBudget, size_t& indexBudget, Assets& assets)
{
    require(group.num_triangles <= indexBudget / 3 && mesh.max_face_triangles <= 32'768,
        "Imported mesh exceeds the triangle or polygon budget.");
    indexBudget -= group.num_triangles * 3;
    part.indices.reserve(group.num_triangles * 3);
    std::unordered_map<Corner, uint32_t, CornerHash> vertices;
    std::vector<std::uint32_t> indices(mesh.max_face_triangles * 3);
    size_t faces = 0;
    for (const auto faceIndex : group.face_indices) {
        if (faces++ % 1024 == 0) assets.cancel();
        const auto& face = mesh.faces.data[faceIndex];
        if (face.num_indices < 3) continue;
        const auto triangles = ufbx_triangulate_face(indices.data(), indices.size(), &mesh, face);
        require(triangles && triangles < face.num_indices, "Cannot triangulate an imported polygon.");
        for (size_t i = 0; i < size_t(triangles) * 3; ++i) {
            const auto corner = indices[i];
            const Corner key{{mesh.vertex_indices.data[corner],
                mesh.vertex_normal.exists ? mesh.vertex_normal.indices.data[corner] : 0,
                mesh.vertex_uv.exists ? mesh.vertex_uv.indices.data[corner] : 0,
                mesh.vertex_color.exists ? mesh.vertex_color.indices.data[corner] : 0}};
            const auto [it, inserted] = vertices.try_emplace(key, uint32_t(part.vertices.size()));
            part.indices.push_back(it->second);
            if (!inserted) continue;
            require(vertexBudget > 0, "Imported mesh exceeds the vertex budget.");
            --vertexBudget;
            Vertex vertex{};
            vertex.position = vec(ufbx_get_vertex_vec3(&mesh.vertex_position, corner));
            vertex.normal = vec(ufbx_get_vertex_vec3(&mesh.vertex_normal, corner));
            if (mesh.vertex_uv.exists) {
                const auto uv = ufbx_get_vertex_vec2(&mesh.vertex_uv, corner);
                require(std::isfinite(uv.x) && std::isfinite(uv.y), "Invalid imported texture coordinate.");
                vertex.uv = {float(uv.x), 1 - float(uv.y)};
            }
            if (skin) weights(vertex, mesh, *skin, corner);
            if (mesh.vertex_color.exists) {
                auto color = ufbx_get_vertex_vec4(&mesh.vertex_color, corner);
                vertex.tint = {float(color.x), float(color.y), float(color.z), float(color.w)};
            }
            part.vertices.push_back(vertex);
        }
    }
}
}

Model readUfbx(Assets& assets, bool fbx)
{
    const auto bytes = assets.mapSource();
    External external{assets, assets.root, {}, {}};
    const auto filename = utf8(assets.source.native());
    ufbx_load_opts options{};
    options.filename = {filename.data(), filename.size()};
    options.temp_allocator.memory_limit = fbx ? 384 * MiB : 128 * MiB;
    options.result_allocator.memory_limit = fbx ? 384 * MiB : 128 * MiB;
    options.node_depth_limit = 128;
    options.generate_missing_normals = true;
    options.normalize_normals = true;
    options.strict = true;
    options.file_format = fbx ? UFBX_FILE_FORMAT_FBX : UFBX_FILE_FORMAT_OBJ;
    options.load_external_files = !fbx;
    options.clean_skin_weights = true;
    options.use_blender_pbr_material = true;
    options.open_file_cb.fn = openMaterial;
    options.open_file_cb.user = &external;
    options.progress_cb.fn = progress;
    options.progress_cb.user = &assets;
    options.progress_interval_hint = 64 * 1024;
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_HELPER_NODES;
    options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1.0;
    ufbx_error error{};
    std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_memory(bytes.data.get(), bytes.size, &options, &error), ufbx_free_scene);
    assets.cancel();
    if (external.error) std::rethrow_exception(external.error);
    if (!scene) {
        char message[512]{};
        ufbx_format_error(message, sizeof(message), &error);
        throw std::runtime_error(message);
    }
    require(scene->nodes.count <= 4096, "Imported scene exceeds the node budget.");
    Model model;
    Materials materials{model, assets, external.materialRoot, {}};
    model.nodes.resize(scene->nodes.count);
    size_t vertices = 1'000'000, indices = 3'000'000;
    size_t jointBudget = MaxSceneJointBindings;
    for (const auto* node : scene->nodes) {
        assets.cancel();
        const auto id = node->typed_id;
        model.nodes[id] = {node->parent ? int(node->parent->typed_id) : -1, local(node->local_transform), {}};
        if (!fbx) model.nodes[id].matrix = matrix(node->node_to_parent);
        if (!node->mesh) continue;
        const auto& mesh = *node->mesh;
        require(mesh.skin_deformers.count <= 1, "Multiple FBX skin deformers on one mesh are unsupported.");
        const auto* skin = mesh.skin_deformers.count ? mesh.skin_deformers.data[0] : nullptr;
        require(!skin || skin->skinning_method == UFBX_SKINNING_METHOD_LINEAR,
            "FBX skin requires linear blend weights.");
        const int binding = skin ? attachSkin(model, *node, *skin, jointBudget) : -1;
        for (const auto& group : mesh.material_parts) {
            if (!group.num_triangles) continue;
            require(model.parts.size() < 384, "Imported scene exceeds the primitive budget.");
            Part part;
            part.node = int(id);
            part.skin = binding;
            if (group.index < node->materials.count) materials.assign(part, node->materials.data[group.index]);
            require((part.maps[0].image < 0 && part.maps[size_t(Map::Emissive)].image < 0 && part.maps[size_t(Map::Opacity)].image < 0) || mesh.vertex_uv.exists, "Textured mesh is missing UV coordinates.");
            appendMesh(part, mesh, group, skin, vertices, indices, assets);
            if (!part.vertices.empty()) model.parts.push_back(std::move(part));
        }
    }
    std::vector<unsigned> stack{scene->root_node->typed_id};
    while (!stack.empty()) {
        const unsigned id = stack.back();
        stack.pop_back();
        model.order.push_back(id);
        for (const auto* child : scene->nodes.data[id]->children) stack.push_back(child->typed_id);
    }
    require(!model.parts.empty(), "Imported scene contains no supported triangles.");
    if (fbx) animations(model, *scene, assets);
    frameModel(model);
    return model;
}
