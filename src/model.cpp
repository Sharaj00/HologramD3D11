#include "assets.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <charconv>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <unordered_map>

#pragma warning(push, 0)
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#pragma warning(pop)

using namespace DirectX;

namespace {
struct ParserMemory {
    size_t used = 0;
    struct alignas(std::max_align_t) Block { size_t size; };

    static void* allocate(void* context, size_t size)
    {
        auto& self = *static_cast<ParserMemory*>(context);
        if (size > 64 * MiB - self.used) return nullptr;
        auto* block = static_cast<Block*>(malloc(sizeof(Block) + size));
        if (!block) return nullptr;
        block->size = size;
        self.used += size;
        return block + 1;
    }

    static void release(void* context, void* pointer)
    {
        if (!pointer) return;
        auto* block = static_cast<Block*>(pointer) - 1;
        static_cast<ParserMemory*>(context)->used -= block->size;
        free(block);
    }
};

struct ExpandedAccessor {
    cgltf_buffer buffer{};
    cgltf_buffer_view view{};
    std::vector<std::uint8_t> bytes;
};

void validate(cgltf_data& data, std::vector<ExpandedAccessor>& expanded, Assets& assets, bool vrm)
{
    require(data.nodes_count <= 4096 && data.meshes_count <= 512 && data.skins_count <= 128 &&
            data.images_count <= 128 && data.accessors_count <= 8192 &&
            data.buffer_views_count <= 8192, "GLTF exceeds scene limits.");
    for (size_t i = 0; i < data.extensions_required_count; ++i) {
        const std::string_view extension(data.extensions_required[i]);
        require(extension == "KHR_materials_emissive_strength" || extension == "KHR_materials_unlit" || extension == "KHR_texture_transform" ||
            (vrm && (extension == "VRM" || extension == "VRMC_vrm" ||
                extension == "VRMC_materials_mtoon" || extension == "VRMC_springBone")),
            "GLTF requires an unsupported extension.");
    }

    for (size_t i = 0; i < data.buffer_views_count; ++i) {
        const auto& view = data.buffer_views[i];
        require(view.buffer && view.buffer->data && view.offset <= view.buffer->size &&
                view.size <= view.buffer->size - view.offset && !view.has_meshopt_compression,
            "Invalid or compressed GLTF buffer view.");
    }
    expanded.resize(data.accessors_count);
    size_t sparseBudget = 32 * MiB;
    for (size_t i = 0; i < data.accessors_count; ++i) {
        auto& a = data.accessors[i];
        const size_t element = cgltf_calc_size(a.type, a.component_type);
        require(element && a.count > 0 && a.count <= 3'000'000 && a.stride >= element && a.stride <= 256,
            "Invalid GLTF accessor.");
        if (a.buffer_view) {
            const auto& view = *a.buffer_view;
            const size_t alignment = cgltf_component_size(a.component_type);
            require(alignment && a.offset <= view.size && element <= view.size - a.offset &&
                    (a.count - 1) <= (view.size - a.offset - element) / a.stride &&
                    (view.offset + a.offset) % alignment == 0 && a.stride % alignment == 0,
                "GLTF accessor extends past its buffer view or is misaligned.");
        } else {
            require(a.is_sparse, "GLTF accessor has no data.");
        }
        if (!a.is_sparse) continue;
        assets.cancel();
        require(element <= sparseBudget / a.count, "Sparse accessors exceed their expansion budget.");
        sparseBudget -= a.count * element;
        const auto& sparse = a.sparse;
        auto& holder = expanded[i];
        holder.bytes.resize(a.count * element);
        const auto* indices = sparse.indices_buffer_view;
        const auto* values = sparse.values_buffer_view;
        const size_t indexSize = cgltf_component_size(sparse.indices_component_type);
        require(indices && values && sparse.count && sparse.count <= a.count &&
            (sparse.indices_component_type == cgltf_component_type_r_8u ||
             sparse.indices_component_type == cgltf_component_type_r_16u ||
             sparse.indices_component_type == cgltf_component_type_r_32u) &&
            sparse.indices_byte_offset <= indices->size && sparse.values_byte_offset <= values->size &&
            sparse.count <= (indices->size - sparse.indices_byte_offset) / indexSize &&
            sparse.count <= (values->size - sparse.values_byte_offset) / element,
            "Invalid sparse accessor data.");
        if (a.buffer_view) {
            const auto* base = cgltf_buffer_view_data(a.buffer_view) + a.offset;
            for (size_t k = 0; k < a.count; ++k)
                std::memcpy(holder.bytes.data() + k * element, base + k * a.stride, element);
        }
        const auto* indexData = cgltf_buffer_view_data(indices) + sparse.indices_byte_offset;
        const auto* valueData = cgltf_buffer_view_data(values) + sparse.values_byte_offset;
        uint32_t previous = 0;
        for (size_t k = 0; k < sparse.count; ++k) {
            uint32_t index = 0;
            std::memcpy(&index, indexData + k * indexSize, indexSize);
            require(index < a.count && (!k || index > previous), "Invalid sparse accessor index.");
            previous = index;
            std::memcpy(holder.bytes.data() + size_t(index) * element, valueData + k * element, element);
        }
        holder.buffer.data = holder.bytes.data();
        holder.buffer.size = holder.bytes.size();
        holder.view.buffer = &holder.buffer;
        holder.view.size = holder.bytes.size();
        a.buffer_view = &holder.view;
        a.offset = 0;
        a.stride = element;
        a.is_sparse = false;
    }
    require(cgltf_validate(&data) == cgltf_result_success, "GLTF structure failed validation.");
}

const char* extension(const cgltf_extension* extensions, size_t count, std::string_view name)
{
    for (size_t i = 0; i < count; ++i)
        if (extensions[i].name && extensions[i].name == name) return extensions[i].data;
    return nullptr;
}

class ExtensionJson {
public:
    explicit ExtensionJson(const char* raw)
    {
        if (!raw) return;
        source_ = raw;
        jsmn_parser parser{};
        jsmn_init(&parser);
        const int count = jsmn_parse(&parser, source_.data(), source_.size(), nullptr, 0);
        require(count > 0 && count <= 128'000, "VRM extension metadata exceeds the parser budget.");
        tokens_.resize(size_t(count) + 1);
        jsmn_init(&parser);
        const int complete = jsmn_parse(&parser, source_.data(), source_.size(), tokens_.data(), tokens_.size());
        require(complete > 0, "Invalid VRM extension metadata.");
        tokens_.resize(complete);
    }

    int field(int index, std::string_view name) const
    {
        if (!valid(index) || tokens_[index].type != JSMN_OBJECT) return -1;
        const int end = stop(index);
        for (int i = index + 1; i + 1 < end; i = stop(i + 1)) {
            if (value(i) == name) return i + 1;
        }
        return -1;
    }

    int item(int index, size_t indexInArray) const
    {
        if (!valid(index) || tokens_[index].type != JSMN_ARRAY) return -1;
        const int end = stop(index);
        for (int i = index + 1; i < end; i = stop(i))
            if (!indexInArray--) return i;
        return -1;
    }

    std::string_view value(int index) const
    {
        if (!valid(index)) return {};
        const auto& token = tokens_[index];
        return source_.substr(token.start, token.end - token.start);
    }

    float number(int index, float fallback) const
    {
        const auto raw = value(index);
        if (raw.empty()) return fallback;
        float result;
        const auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), result);
        return error == std::errc{} && end == raw.data() + raw.size() && std::isfinite(result) ?
            std::clamp(result, -1e5f, 1e5f) : fallback;
    }

    XMFLOAT3 color(int index, XMFLOAT3 fallback) const
    {
        return {std::clamp(number(item(index, 0), fallback.x), 0.f, 1.f),
            std::clamp(number(item(index, 1), fallback.y), 0.f, 1.f),
            std::clamp(number(item(index, 2), fallback.z), 0.f, 1.f)};
    }

private:
    bool valid(int i) const { return i >= 0 && size_t(i) < tokens_.size(); }
    int stop(int index) const
    {
        const auto last = tokens_[index].end;
        int next = index + 1;
        while (valid(next) && tokens_[next].start < last) ++next;
        return next;
    }
    std::string_view source_;
    std::vector<jsmntok_t> tokens_;
};

void read(const cgltf_accessor* a, size_t index, float* value, size_t count)
{
    require(a && index < a->count && cgltf_num_components(a->type) == count &&
            cgltf_accessor_read_float(a, index, value, count) &&
            std::all_of(value, value + count, [](float x) {
                return std::isfinite(x) && std::abs(x) <= 1e9f;
            }), "Invalid GLB accessor value.");
}

const cgltf_accessor* attribute(const cgltf_primitive& primitive, cgltf_attribute_type type, int set = 0)
{
    for (size_t i = 0; i < primitive.attributes_count; ++i) {
        const auto& a = primitive.attributes[i];
        if (a.type == type && a.index == set) return a.data;
    }
    return nullptr;
}

void readGeometry(Part& part, const cgltf_primitive& source, size_t jointCount,
                  size_t& vertexBudget, size_t& indexBudget, std::span<const float> morphWeights,
                  Assets& assets)
{
    require(source.type == cgltf_primitive_type_triangles && source.targets_count <= 128 &&
            !source.has_draco_mesh_compression, "Use uncompressed triangle primitives within the morph budget.");
    const auto* positions = attribute(source, cgltf_attribute_type_position);
    const auto* normals = attribute(source, cgltf_attribute_type_normal);
    const auto* uvs = attribute(source, cgltf_attribute_type_texcoord);
    const auto* uv1 = attribute(source, cgltf_attribute_type_texcoord, 1);
    const auto* tint = attribute(source, cgltf_attribute_type_color);
    const auto* tangent = attribute(source, cgltf_attribute_type_tangent);
    const auto* joints = attribute(source, cgltf_attribute_type_joints);
    const auto* weights = attribute(source, cgltf_attribute_type_weights);
    require(positions && positions->count <= vertexBudget, "GLB vertex budget exceeded or POSITION is missing.");
    for (const auto& map : part.maps)
        require(map.image < 0 || (map.uv == 0 ? uvs : uv1), "Texture references a missing UV set.");
    require(!tint || tint->type == cgltf_type_vec3 || tint->type == cgltf_type_vec4, "Invalid COLOR_0 accessor.");
    require(!jointCount || (joints && weights && joints->type == cgltf_type_vec4 &&
            (joints->component_type == cgltf_component_type_r_8u ||
             joints->component_type == cgltf_component_type_r_16u)),
        "A skinned primitive requires JOINTS_0 and WEIGHTS_0.");
    for (size_t i = 0; i < source.attributes_count; ++i) {
        const auto& a = source.attributes[i];
        require(a.index == 0 || (a.type != cgltf_attribute_type_joints &&
            a.type != cgltf_attribute_type_weights), "At most four skin influences per vertex are supported.");
    }

    vertexBudget -= positions->count;
    part.vertices.resize(positions->count);
    for (size_t i = 0; i < part.vertices.size(); ++i) {
        Vertex& v = part.vertices[i];
        read(positions, i, &v.position.x, 3);
        if (normals) read(normals, i, &v.normal.x, 3);
        if (uvs) read(uvs, i, &v.uv.x, 2);
        if (uv1) read(uv1, i, &v.uv1.x, 2);
        if (tint) read(tint, i, &v.tint.x, cgltf_num_components(tint->type));
        if (tangent) read(tangent, i, &v.tangent.x, 4);
        if (jointCount) {
            unsigned indices[4]{};
            float blend[4]{};
            require(cgltf_accessor_read_uint(joints, i, indices, 4), "Cannot read GLB joint indices.");
            read(weights, i, blend, 4);
            require(std::all_of(indices, indices + 4, [jointCount](unsigned j) { return j < jointCount; }) &&
                    std::all_of(blend, blend + 4, [](float w) { return w >= 0; }), "Invalid skin influence.");
            const float total = std::accumulate(blend, blend + 4, 0.f);
            require(total > 0, "Skin influence weights sum to zero.");
            v.joints = {indices[0], indices[1], indices[2], indices[3]};
            v.weights = {blend[0] / total, blend[1] / total, blend[2] / total, blend[3] / total};
        }
    }

    for (size_t target = 0; target < std::min(source.targets_count, morphWeights.size()); ++target) {
        const float weight = morphWeights[target];
        require(std::isfinite(weight), "Invalid default morph weight.");
        if (weight == 0) continue;
        const auto& morph = source.targets[target];
        for (size_t attributeIndex = 0; attributeIndex < morph.attributes_count; ++attributeIndex) {
            const auto& attribute = morph.attributes[attributeIndex];
            if (attribute.type != cgltf_attribute_type_position && attribute.type != cgltf_attribute_type_normal &&
                    attribute.type != cgltf_attribute_type_tangent) continue;
            for (size_t i = 0; i < part.vertices.size(); ++i) {
                if (i % 4096 == 0) assets.cancel();
                float delta[3]{};
                read(attribute.data, i, delta, 3);
                auto& v = part.vertices[i];
                auto* components = attribute.type == cgltf_attribute_type_position ? &v.position.x :
                    attribute.type == cgltf_attribute_type_normal ? &v.normal.x : &v.tangent.x;
                for (int j = 0; j < 3; ++j) components[j] += delta[j] * weight;
            }
        }
    }

    const size_t count = source.indices ? source.indices->count : positions->count;
    require(count >= 3 && count % 3 == 0 && count <= indexBudget, "Invalid GLB triangle indices or index budget exceeded.");
    indexBudget -= count;
    part.indices.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const size_t index = source.indices ? cgltf_accessor_read_index(source.indices, i) : i;
        require(index < part.vertices.size(), "GLB vertex index is out of range.");
        part.indices[i] = std::uint32_t(index);
    }
    if (!normals) {
        for (size_t i = 0; i < count; i += 3) {
            auto& a = part.vertices[part.indices[i]];
            auto& b = part.vertices[part.indices[i + 1]];
            auto& c = part.vertices[part.indices[i + 2]];
            const auto normal = XMVector3Cross(XMLoadFloat3(&b.position) - XMLoadFloat3(&a.position),
                XMLoadFloat3(&c.position) - XMLoadFloat3(&a.position));
            for (Vertex* v : {&a, &b, &c})
                XMStoreFloat3(&v->normal, XMLoadFloat3(&v->normal) + normal);
        }
    }
}

Clip readClip(const cgltf_animation& animation, const cgltf_data& gltf, size_t& budget)
{
    require(animation.channels_count <= 512, "Animation clip has too many channels.");
    Clip clip;
    if (animation.name) clip.name = wide(animation.name);
    for (size_t i = 0; i < animation.channels_count; ++i) {
        const auto& channel = animation.channels[i];
        if (channel.target_path == cgltf_animation_path_type_weights) continue;
        require(channel.target_node && !channel.target_node->has_matrix,
            "Animation must target a node with a TRS transform.");
        const auto& sampler = *channel.sampler;
        require(sampler.interpolation == cgltf_interpolation_type_linear ||
                sampler.interpolation == cgltf_interpolation_type_step,
            "Animation requires LINEAR or STEP interpolation.");
        Track track{};
        track.node = unsigned(channel.target_node - gltf.nodes);
        track.step = sampler.interpolation == cgltf_interpolation_type_step;
        switch (channel.target_path) {
        case cgltf_animation_path_type_translation: track.channel = Channel::Translation; break;
        case cgltf_animation_path_type_rotation: track.channel = Channel::Rotation; break;
        case cgltf_animation_path_type_scale: track.channel = Channel::Scale; break;
        default: throw std::runtime_error("Only translation, rotation and scale channels are supported.");
        }
        const size_t keys = sampler.input->count;
        require(keys <= budget, "Animation key budget exceeded.");
        budget -= keys;
        track.times.resize(keys);
        track.values.resize(keys);
        for (size_t key = 0; key < keys; ++key) {
            read(sampler.input, key, &track.times[key], 1);
            require(track.times[key] >= 0 && (!key || track.times[key] > track.times[key - 1]),
                "Animation key times must increase.");
            auto& value = track.values[key];
            read(sampler.output, key, &value.x, track.channel == Channel::Rotation ? 4 : 3);
            if (track.channel == Channel::Rotation) {
                const auto quaternion = XMLoadFloat4(&value);
                require(XMVectorGetX(XMVector4LengthSq(quaternion)) > 1e-12f, "Invalid animation quaternion.");
                XMStoreFloat4(&value, XMQuaternionNormalize(quaternion));
            }
        }
        clip.duration = std::max(clip.duration, track.times.back());
        clip.tracks.push_back(std::move(track));
    }
    return clip;
}

}

void frameModel(Model& model)
{
    std::vector<Transform> transforms;
    std::vector<XMFLOAT4X4> globals;
    model.pose(-1, 0, transforms, globals);
    std::array<XMFLOAT4X4, MaxJoints> joints{};
    auto low = XMVectorReplicate(std::numeric_limits<float>::max()), high = -low;
    for (const auto& part : model.parts) {
        if (part.skin >= 0) model.palette(unsigned(part.skin), globals, joints.data());
        const auto world = XMLoadFloat4x4(&globals[part.node]);
        for (const auto& v : part.vertices) {
            const auto position = XMVectorSetW(XMLoadFloat3(&v.position), 1);
            XMVECTOR p = XMVectorZero();
            if (part.skin < 0) {
                p = XMVector4Transform(position, world);
            } else {
                const unsigned ids[] = {v.joints.x, v.joints.y, v.joints.z, v.joints.w};
                const float weights[] = {v.weights.x, v.weights.y, v.weights.z, v.weights.w};
                for (unsigned j = 0; j < 4; ++j)
                    p += XMVector4Transform(position, XMLoadFloat4x4(&joints[ids[j]])) * weights[j];
            }
            require(!XMVector3IsNaN(p) && !XMVector3IsInfinite(p), "Scene transforms overflow.");
            low = XMVectorMin(low, p);
            high = XMVectorMax(high, p);
        }
    }
    XMStoreFloat3(&model.center, (low + high) * .5f);
    XMStoreFloat3(&model.halfExtent, (high - low) * .5f);
    model.radius = XMVectorGetX(XMVector3Length(high - low)) * .5f;
    require(std::isfinite(model.radius) && model.radius > 1e-8f, "GLB has no usable scene bounds.");
}

namespace {
Model gltfModel(Assets& assets)
{
    const auto cancel = [&] { assets.cancel(); };
    const auto bytes = assets.mapSource();
    cancel();
    ParserMemory memory;
    cgltf_options options{};
    const auto ext = lowerExtension(assets.source);
    const bool vrm = ext == L".vrm";
    options.type = ext == L".gltf" ? cgltf_file_type_gltf : cgltf_file_type_glb;
    options.memory = {ParserMemory::allocate, ParserMemory::release, &memory};
    cgltf_data* raw = nullptr;
    require(cgltf_parse(&options, bytes.data.get(), bytes.size, &raw) == cgltf_result_success, "Invalid GLB header or JSON.");
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> gltf(raw, cgltf_free);
    require(gltf->buffers_count && gltf->buffers_count <= 128, "GLTF has no buffers or too many buffers.");
    std::vector<std::vector<std::uint8_t>> buffers(gltf->buffers_count);
    for (size_t i = 0; i < gltf->buffers_count; ++i) {
        auto& buffer = gltf->buffers[i];
        if (buffer.uri) {
            buffers[i] = assets.uri(buffer.uri, false);
            require(buffer.size <= buffers[i].size(), "GLTF buffer is shorter than its declared byteLength.");
            buffer.data = buffers[i].data();
        } else {
            require(i == 0 && gltf->bin && buffer.size <= gltf->bin_size, "GLTF embedded buffer is missing or truncated.");
            buffer.data = const_cast<void*>(gltf->bin);
        }
    }
    std::vector<ExpandedAccessor> expanded;
    validate(*gltf, expanded, assets, vrm);
    cancel();
    const auto* legacyVrm = extension(gltf->data_extensions, gltf->data_extensions_count, "VRM");
    const auto* modernVrm = extension(gltf->data_extensions, gltf->data_extensions_count, "VRMC_vrm");
    require(!vrm || legacyVrm || modernVrm, "The file has no VRM 0.x or 1.0 avatar extension.");
    const ExtensionJson vrm0(legacyVrm);
    Model model;
    model.reverseFront = legacyVrm && !modernVrm;
    const auto* scene = gltf->scene ? gltf->scene : gltf->scenes;
    require(scene && scene->nodes_count, "GLB has no default scene.");
    model.nodes.reserve(gltf->nodes_count);
    std::vector<std::pair<unsigned, unsigned>> ordered;
    for (unsigned i = 0; i < gltf->nodes_count; ++i) {
        const auto& n = gltf->nodes[i];
        Node node{};
        node.parent = n.parent ? int(n.parent - gltf->nodes) : -1;
        node.transform.translation = XMFLOAT3(n.translation);
        node.transform.rotation = XMFLOAT4(n.rotation);
        node.transform.scale = XMFLOAT3(n.scale);
        if (n.has_matrix) node.matrix.emplace(n.matrix);
        size_t depth = 0;
        for (const auto* parent = n.parent; parent; parent = parent->parent)
            require(++depth <= 128, "GLB node hierarchy is too deep.");
        ordered.emplace_back(unsigned(depth), i);
        model.nodes.push_back(node);
    }
    std::sort(ordered.begin(), ordered.end());

    size_t jointBudget = MaxSceneJointBindings;
    for (size_t i = 0; i < gltf->skins_count; ++i) {
        const auto& source = gltf->skins[i];
        require(source.joints_count && source.joints_count <= MaxJoints, "Skin joint count is empty or exceeds the per-skin limit.");
        require(source.joints_count <= jointBudget, "Model exceeds the total joint binding budget.");
        jointBudget -= source.joints_count;
        Skin skin;
        skin.joints.reserve(source.joints_count);
        skin.inverseBind.reserve(source.joints_count);
        for (size_t index = 0; index < source.joints_count; ++index) {
            require(source.joints[index] != nullptr, "Missing skin joint.");
            skin.joints.push_back(unsigned(source.joints[index] - gltf->nodes));
            XMFLOAT4X4 matrix;
            XMStoreFloat4x4(&matrix, XMMatrixIdentity());
            if (source.inverse_bind_matrices) read(source.inverse_bind_matrices, index, &matrix.m[0][0], 16);
            skin.inverseBind.push_back(matrix);
        }
        model.skins.push_back(std::move(skin));
    }

    size_t vertexBudget = 1'000'000, indexBudget = 3'000'000;
    std::vector<bool> active(gltf->nodes_count);
    for (size_t i = 0; i < scene->nodes_count; ++i) active[scene->nodes[i] - gltf->nodes] = true;
    std::unordered_map<const cgltf_image*, int> images;
    for (const auto& entry : ordered) {
        cancel();
        const unsigned id = entry.second;
        model.order.push_back(id);
        const auto& node = gltf->nodes[id];
        if (node.parent) active[id] = active[node.parent - gltf->nodes];
        if (!active[id] || !node.mesh) continue;
        require(!node.has_mesh_gpu_instancing, "GPU instancing is not supported.");
        for (size_t i = 0; i < node.mesh->primitives_count; ++i) {
            cancel();
            require(model.parts.size() < 384, "GLB has more than 384 primitive instances.");
            const auto& primitive = node.mesh->primitives[i];
            Part part;
            part.node = int(id);
            if (node.skin) part.skin = int(node.skin - gltf->skins);
            part.metallic = 1;
            part.roughness = 1;
            if (const auto* m = primitive.material) {
                const auto& pbr = m->pbr_metallic_roughness;
                part.color = XMFLOAT4(pbr.base_color_factor);
                part.metallic = pbr.metallic_factor;
                part.roughness = pbr.roughness_factor;
                const float strength = m->has_emissive_strength ? m->emissive_strength.emissive_strength : 1.f;
                require(std::isfinite(strength) && strength >= 0, "Invalid emissive strength.");
                const XMFLOAT3 emission(m->emissive_factor);
                XMStoreFloat3(&part.emissive, XMLoadFloat3(&emission) * std::min(strength, 65504.f));
                part.occlusion = m->occlusion_texture.scale;
                part.normalScale = m->normal_texture.scale;
                part.alpha = m->alpha_mode == cgltf_alpha_mode_mask ? Alpha::Mask :
                    m->alpha_mode == cgltf_alpha_mode_blend ? Alpha::Blend : Alpha::Opaque;
                part.cutoff = m->alpha_cutoff;
                part.doubleSided = m->double_sided != 0;
                part.unlit = m->unlit != 0;
                cgltf_texture_view maps[MapCount] = {pbr.base_color_texture, pbr.metallic_roughness_texture,
                    m->normal_texture, m->occlusion_texture, m->emissive_texture};
                const auto setTexture = [&](size_t channel, float index, float uv) {
                    if (index >= 0 && index < float(gltf->textures_count) && index == std::floor(index) &&
                        (uv == 0 || uv == 1)) {
                        maps[channel].texture = gltf->textures + size_t(index);
                        maps[channel].texcoord = int(uv);
                    }
                };
                if (const auto* metadata = extension(m->extensions, m->extensions_count, "VRMC_materials_mtoon")) {
                    const ExtensionJson json(metadata);
                    Toon toon;
                    toon.shade = json.color(json.field(0, "shadeColorFactor"), toon.shade);
                    toon.outline = json.color(json.field(0, "outlineColorFactor"), toon.outline);
                    toon.shift = json.number(json.field(0, "shadingShiftFactor"), 0);
                    toon.toony = std::clamp(json.number(json.field(0, "shadingToonyFactor"), .9f), 0.f, 1.f);
                    const auto mode = json.value(json.field(0, "outlineWidthMode"));
                    toon.outlineMode = mode == "worldCoordinates" ? 1u : mode == "screenCoordinates" ? 2u : 0u;
                    toon.width = std::clamp(json.number(json.field(0, "outlineWidthFactor"), 0), 0.f, .2f);
                    const auto shade = json.field(0, "shadeMultiplyTexture");
                    setTexture(5, json.number(json.field(shade, "index"), -1),
                        json.number(json.field(shade, "texCoord"), 0));
                    part.toon = toon;
                } else if (model.reverseFront) {
                    const auto legacy = vrm0.item(vrm0.field(0, "materialProperties"), size_t(m - gltf->materials));
                    if (vrm0.value(vrm0.field(legacy, "shader")) == "VRM/MToon") {
                        Toon toon;
                        const auto colors = vrm0.field(legacy, "vectorProperties");
                        const auto values = vrm0.field(legacy, "floatProperties");
                        const auto textures = vrm0.field(legacy, "textureProperties");
                        toon.shade = vrm0.color(vrm0.field(colors, "_ShadeColor"), toon.shade);
                        toon.outline = vrm0.color(vrm0.field(colors, "_OutlineColor"), toon.outline);
                        toon.shift = -vrm0.number(vrm0.field(values, "_ShadeShift"), 0);
                        toon.toony = std::clamp(vrm0.number(vrm0.field(values, "_ShadeToony"), .9f), 0.f, 1.f);
                        toon.outlineMode = unsigned(std::clamp(vrm0.number(vrm0.field(values, "_OutlineWidthMode"), 0), 0.f, 2.f));
                        toon.width = std::clamp(vrm0.number(vrm0.field(values, "_OutlineWidth"), 0) * .01f, 0.f, .2f);
                        setTexture(0, vrm0.number(vrm0.field(textures, "_MainTex"), -1), 0);
                        setTexture(5, vrm0.number(vrm0.field(textures, "_ShadeTexture"), -1), 0);
                        part.toon = toon;
                    }
                }
                for (size_t channel = 0; channel < MapCount; ++channel) {
                    const auto& texture = maps[channel];
                    if (!texture.texture) continue;
                    const auto* image = texture.texture->image;
                    const int uv = texture.has_transform && texture.transform.has_texcoord ?
                        texture.transform.texcoord : texture.texcoord;
                    require(image && uv >= 0 && uv <= 1, "Use PNG/JPEG textures on TEXCOORD_0 or TEXCOORD_1.");
                    auto& map = part.maps[channel];
                    map.uv = unsigned(uv);
                    if (texture.has_transform) {
                        const auto& t = texture.transform;
                        const float c = std::cos(t.rotation), s = std::sin(t.rotation);
                        for (const float v : {c, s, t.scale[0], t.scale[1], t.offset[0], t.offset[1]})
                            require(std::isfinite(v) && std::abs(v) <= 1e5f, "Invalid texture transform.");
                        map.transformed = true;
                        map.u = {c * t.scale[0], -s * t.scale[1], t.offset[0]};
                        map.v = {s * t.scale[0], c * t.scale[1], t.offset[1]};
                    }
                    if (const auto* sampler = texture.texture->sampler) {
                        map.addressU = sampler->wrap_s;
                        map.addressV = sampler->wrap_t;
                    }
                    const auto [it, inserted] = images.try_emplace(image, int(model.images.size()));
                    if (inserted) {
                        if (image->uri) {
                            model.images.push_back(assets.image(assets.uri(image->uri, true), &model));
                        } else {
                            require(image->buffer_view != nullptr, "Texture has no image data.");
                            const auto& view = *image->buffer_view;
                            model.images.push_back(assets.image({cgltf_buffer_view_data(&view), view.size}, &model));
                        }
                    }
                    map.image = it->second;
                }
            }
            const size_t jointCount = part.skin < 0 ? 0 : model.skins[part.skin].joints.size();
            const auto morph = node.weights ? std::span(node.weights, node.weights_count) :
                std::span(node.mesh->weights, node.mesh->weights_count);
            readGeometry(part, primitive, jointCount, vertexBudget, indexBudget, morph, assets);
            model.parts.push_back(std::move(part));
        }
    }
    require(!model.parts.empty(), "The scene contains no supported triangle meshes.");
    cancel();
    require(gltf->animations_count <= 128, "GLB has too many animation clips.");
    size_t animationBudget = 500'000;
    for (size_t i = 0; i < gltf->animations_count; ++i) {
        cancel();
        auto clip = readClip(gltf->animations[i], *gltf, animationBudget);
        if (clip.name.empty()) clip.name = L"Clip " + std::to_wstring(i + 1);
        model.clips.push_back(std::move(clip));
    }
    frameModel(model);
    cancel();
    return model;
}

}
Model readModel(const fs::path& path, const std::atomic_uint64_t& latest, std::uint64_t request)
{
    Assets assets(path, latest, request);
    const auto extension = lowerExtension(path);
    if (extension == L".glb" || extension == L".gltf" || extension == L".vrm") return gltfModel(assets);
    if (extension == L".obj" || extension == L".fbx") return readUfbx(assets, extension == L".fbx");
    if (extension == L".stl") return readStl(assets);
    throw std::runtime_error("Unsupported model extension.");
}

void Model::pose(int clip, float seconds, std::vector<Transform>& transforms, std::vector<XMFLOAT4X4>& globals) const
{
    transforms.resize(nodes.size());
    globals.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) transforms[i] = nodes[i].transform;
    if (clip >= 0) for (const auto& track : clips[clip].tracks) {
        const auto after = std::upper_bound(track.times.begin(), track.times.end(), seconds);
        const size_t right = size_t(after - track.times.begin());
        const size_t left = right ? right - 1 : 0;
        const auto a = XMLoadFloat4(&track.values[left]);
        XMVECTOR value = a;
        if (!track.step && right && right < track.times.size()) {
            const auto b = XMLoadFloat4(&track.values[right]);
            const float t = (seconds - track.times[left]) / (track.times[right] - track.times[left]);
            value = track.channel == Channel::Rotation ? XMQuaternionSlerp(a, b, t) : XMVectorLerp(a, b, t);
        }
        auto& transform = transforms[track.node];
        switch (track.channel) {
        case Channel::Rotation: XMStoreFloat4(&transform.rotation, value); break;
        case Channel::Translation: XMStoreFloat3(&transform.translation, value); break;
        case Channel::Scale: XMStoreFloat3(&transform.scale, value); break;
        }
    }
    for (unsigned i : order) {
        const auto& node = nodes[i];
        const auto& t = transforms[i];
        auto matrix = node.matrix ? XMLoadFloat4x4(&*node.matrix) :
            XMMatrixScalingFromVector(XMLoadFloat3(&t.scale)) *
            XMMatrixRotationQuaternion(XMLoadFloat4(&t.rotation)) *
            XMMatrixTranslationFromVector(XMLoadFloat3(&t.translation));
        if (node.parent >= 0) matrix *= XMLoadFloat4x4(&globals[node.parent]);
        XMStoreFloat4x4(&globals[i], matrix);
    }
}

void Model::palette(unsigned index, const std::vector<XMFLOAT4X4>& globals, XMFLOAT4X4* matrices) const
{
    const auto& skin = skins[index];
    for (size_t i = 0; i < skin.joints.size(); ++i)
        XMStoreFloat4x4(matrices + i, XMLoadFloat4x4(&skin.inverseBind[i]) *
            XMLoadFloat4x4(&globals[skin.joints[i]]));
}
