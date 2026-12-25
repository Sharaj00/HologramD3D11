"""Run in Blender background mode to export the original rigged FBX fixtures."""
from pathlib import Path
import math
import bpy

root = Path(__file__).resolve().parents[1] / "skin/HologramD3D11/@Resources/models"
bpy.ops.wm.read_factory_settings(use_empty=True)
rig_data = bpy.data.armatures.new("RibbonRig")
rig = bpy.data.objects.new("RibbonRig", rig_data)
bpy.context.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
rig.select_set(True)
bpy.ops.object.mode_set(mode="EDIT")
base = rig_data.edit_bones.new("Base")
base.head, base.tail = (0, 0, -1), (0, 0, 0)
tip = rig_data.edit_bones.new("Tip")
tip.head, tip.tail = (0, 0, 0), (0, 0, 1)
tip.parent = base
tip.use_connect = True
bpy.ops.object.mode_set(mode="OBJECT")

mesh = bpy.data.meshes.new("Ribbon")
rows, vertices, faces = 13, [], []
for row in range(rows):
    for x in (-.43, .43):
        vertices.append((x, 0, 2 * row / (rows - 1) - 1))
    if row:
        i = 2 * row
        faces.append((i - 2, i - 1, i + 1, i))
mesh.from_pydata(vertices, [], faces)
mesh.update()
obj = bpy.data.objects.new("Ribbon", mesh)
bpy.context.collection.objects.link(obj)
obj.parent = rig
skin = obj.modifiers.new("Ribbon skin", "ARMATURE")
skin.object = rig

bottom = obj.vertex_groups.new(name="Base")
top = obj.vertex_groups.new(name="Tip")
for i, (_, _, z) in enumerate(vertices):
    amount = max(0, min(1, .5 + z))
    bottom.add([i], 1 - amount, "REPLACE")
    top.add([i], amount, "REPLACE")

uv = mesh.uv_layers.new(name="UVMap")
for loop in mesh.loops:
    x, _, z = vertices[loop.vertex_index]
    uv.data[loop.index].uv = ((x + .43) / .86, (z + 1) / 2)

image = bpy.data.images.load(str(root / "assets/grid.png"))
for i, (name, color) in enumerate((("Texture", (1, 1, 1, 1)), ("Amber", (.94, .26, .08, 1)))):
    material = bpy.data.materials.new(name)
    material.diffuse_color = color
    surface = material.node_tree.nodes.get("Principled BSDF")
    surface.inputs["Base Color"].default_value = color
    if i == 0:
        texture = material.node_tree.nodes.new("ShaderNodeTexImage")
        texture.image = image
        material.node_tree.links.new(texture.outputs["Color"], surface.inputs["Base Color"])
    mesh.materials.append(material)
for poly in mesh.polygons:
    poly.material_index = int(poly.index >= rows // 2)
    poly.use_smooth = True

scene = bpy.context.scene
scene.frame_start, scene.frame_end = 1, 49
scene.render.fps = 24
bone = rig.pose.bones["Tip"]
bone.rotation_mode = "XYZ"
for frame, degrees in [(1, 0), (13, 36), (25, 0), (37, -36), (49, 0)]:
    bone.rotation_euler = (0, 0, math.radians(degrees))
    bone.keyframe_insert("rotation_euler", frame=frame)
scene.frame_set(1)
rig.animation_data.action.name = "Ribbon bend"
obj.select_set(True)
for name, path_mode, embed in (("Ribbon-External.fbx", "RELATIVE", False),
                               ("Ribbon-Embedded.fbx", "COPY", True)):
    bpy.ops.export_scene.fbx(filepath=str(root / name), use_selection=True,
                             bake_anim=True, bake_anim_use_nla_strips=False,
                             path_mode=path_mode, embed_textures=embed, add_leaf_bones=False,
                             apply_unit_scale=True, axis_forward="-Z", axis_up="Y")
