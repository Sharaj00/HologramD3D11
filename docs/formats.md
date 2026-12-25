# Model and environment support

## Models

| Format | Geometry | Materials and textures | Skinning and animation | Additional support |
| --- | --- | --- | --- | --- |
| GLB 2.0 | Triangle primitives, multiple nodes and mesh instances | MetallicвЂ“roughness, base color, normal, occlusion, emissive, vertex color, two UV sets, PNG/JPEG, opaque, mask, blend, authored culling and unlit | GPU linear skinning, selectable TRS clips, linear and step interpolation | Embedded data, sparse accessors and baked default morph weights |
| glTF 2.0 | Same as GLB | Same as GLB | Same as GLB | Local subdirectories, external buffers/textures and bounded base64 data URIs |
| Blender (.blend) | Visible objects of the saved active scene through temporary GLB export | Blender glTF exporter subset, including packed textures | Exportable skins and TRS actions | Requires local Blender. Watches the original project while selected. |
| OBJ/MTL | Polygon triangulation, material groups and generated normals | Diffuse color and `map_Kd` from the declared material library, scalar opacity and connected opacity maps | Static only | Relative MTL and texture paths; legacy highlights use the native shading approximation |
| ASCII/binary STL | Triangle meshes with geometric normals | Neutral preview material | Static only | Common binary and ASCII encodings; solid groups share the preview material |
| FBX | Meshes, multiple materials and node hierarchy; axis conversion to right-handed Y-up and meters | Diffuse/base color, emissive color and factor, PNG/JPEG embedded and relative base, opacity and emission textures, scalar opacity/metallic/roughness as exposed by ufbx | Linear skinning and baked TRS stacks | Four strongest influences per vertex; advanced Phong, layered textures, cache deformation, dual-quaternion and FBX morph animation are outside the subset |
| VRM 0.x | glTF path, including sparse morph data and default morph weights; 180В° avatar basis conversion | Basic legacy MToon mapping from VRM material properties and glTF textures | glTF skinning and TRS clips | Runtime expressions, spring bones, humanoid retargeting and avatar behaviors are outside the subset |
| VRM 1.0 | glTF path, including sparse morph data and default morph weights; authored avatar orientation | Core MToon colors, shade textures, direct light response, cutout/blend and opaque/cutout outlines | glTF skinning and TRS clips | Runtime expressions, spring bones, humanoid retargeting and avatar behaviors are outside the subset |

The glTF renderer applies scalar factors alongside bound metallic/roughness maps. It samples color textures in sRGB and data maps in linear space, generates mipmaps, and supports `KHR_texture_transform` on UV sets 0 and 1. Normal mapping uses authored tangents when appropriate and a world-space derivative basis for missing tangents, transformed UVs or UV set 1. Morph targets affect the initial shape through authored weights. Animated weight channels, cubic-spline interpolation, texture compression and the wider glTF material extension family are outside the supported animation/rendering subset.

MetallicвЂ“roughness lighting uses GGX and three configurable lights. Environment lighting uses a diffuse cubemap, roughness-prefiltered radiance and a split-sum lookup. Blend materials use weighted blended order-independent transparency. Nearly opaque texels first write depth; the remaining layers accumulate weighted premultiplied color and multiplicative transmittance with depth writes disabled. The resolve composites them over the opaque scene and emission buffer. A small negative depth bias stabilizes transparent surfaces that are coplanar with opaque geometry. Weighted blending approximates color ordering for differently colored layers, and coincident opaque geometry can still require correction in the source model. FBX and OBJ use explicit opacity connections or scalar opacity; a diffuse image alpha channel does not enable blending by itself. A shared diffuse/opacity image uses its alpha channel, while a separate opacity texture uses its red channel. The renderer shades and composites in linear premultiplied RGBA before tone mapping and encoding the premultiplied DirectComposition surface. Optional 2Г— supersampling downsamples the linear scene before output. Scaling and supersampling share a 4096-pixel maximum scene dimension.

The MToon implementation is a subset of the reference. It renders shade texture/factor, shading shift/toony and screen- or world-space inverted-hull outlines for opaque/masked materials. Outline textures, transparent outlines, transparent Z-write, MatCap, advanced rim and UV animation are outside this subset. The generated avatar fixtures include expression and spring metadata so the mesh path can exercise assets that carry both; those features remain inactive.

## Environment sources

| Source | Supported input |
| --- | --- |
| None | Direct lights only |
| Studio | Procedural panorama |
| Radiance HDR | RGBE scanlines with standard RLE or plain pixels |
| OpenEXR | Single-part scanline RGB with half or float channels |
| PNG/JPEG | Equirectangular image, decoded into linear values using WIC |

GLB, glTF, VRM, FBX and OBJ source files are mapped read-only and can be up to 384 MiB. STL, standalone dependencies and individual encoded images remain capped at 64 MiB. Each import has a 512 MiB input budget covering the source and separately loaded assets, including FBX embedded textures used by materials. The FBX parser caps its temporary and result allocators at 384 MiB each. Geometry limits are 1 million vertices, 3 million indices and 384 primitive instances. OBJ and FBX reuse vertices with matching position, normal, UV and color indices within each material group. Sparse accessor expansion is capped at 32 MiB. The animation parser limits stored keys across clips.

Textured PBR multiplies linear emissive factors by the sRGB-decoded map and KHR_materials_emissive_strength. Authored emission is added before tone mapping even with all lights, IBL and Bloom disabled. Bloom uses a separate premultiplied emission target only when enabled on an emitting scene. Eligible opaque triangle groups can use a reduced index buffer built on the loader worker with locked borders and weighted normals and UVs. Both levels share the original vertices, joint data and textures. The GPU model budget includes optional index buffers.

The shader supports up to 1,024 joints per skin, including FBX's fallback joint for unweighted vertices. Imports allow 16,384 joint bindings across all skins. Model textures accept PNG/JPEG sources up to 8,192 pixels per side. Decoded textures have a 4,096-pixel edge limit and a 96 MiB scene budget. The import halves the largest texture dimensions as needed to fit that budget, keeping RGBA channels independent during reduction so packed masks and RGB values at zero alpha survive. This can soften detail in large assets. The estimated GPU limit remains 176 MiB per scene, including mipmaps, with separate allocations for the current model and a pending replacement. The renderer releases deferred Direct3D upload resources after replacement attempts. [DXGI Trim](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgidevice3-trim)

External assets resolve against the model folder, with MTL textures relative to their library. The import path checks the resolved filesystem location and excludes network, absolute dependency paths, path escapes and reparse points. Imported GLB and glTF resources can use supported subdirectories and bounded base64 payloads. Missing dependencies are reported while the previous scene remains visible.

References consulted for implementation include the [Khronos glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html), [ufbx](https://github.com/ufbx/ufbx/tree/v0.21.3), the [MToon 1.0 specification](https://github.com/vrm-c/vrm-specification/tree/master/specification/VRMC_materials_mtoon-1.0) and [TinyEXR](https://github.com/syoyo/tinyexr/tree/v1.0.13).

## Blender projects

The loader launches a separate local Blender with factory startup, automatic scripts disabled and offline mode. It opens the saved project without its UI and exports visible objects from the active scene to GLB with modifiers applied and animations enabled. Each conversion uses a unique temporary directory. The plugin removes the intermediate GLB after decoding, cancels an outstanding process on replacement or unload and keeps the editor independent. The worker limits the conversion job to 8 GiB committed memory and 180 seconds. The source project and exported GLB each have a 384 MiB file limit. Regular GLB validation and GPU limits apply to the export.

Use trusted local projects only. Blender itself resolves linked libraries, images and other dependencies with the user's permissions. The plugin's native dependency path checks apply to the exported GLB and do not sandbox Blender. Driver-dependent setups may change with scripts disabled.

Use Principled BSDF Base Color and glTF-compatible textures. A viewport display color can differ from the exported material. Bake procedural shaders or simulations before export when needed. The viewer provides its own camera and lighting. Applying modifiers can discard shape keys. Playback uses the supported GLB animation subset and restarts on replacement. If an action disappears the viewer selects the first remaining clip, or the rest pose when there are none.
