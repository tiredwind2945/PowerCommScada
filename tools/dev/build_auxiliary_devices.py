"""Bake the Web equipment kit with Blender 5.3 in an empty session.

blender --background --factory-startup --python tools/dev/build_auxiliary_devices.py
No project data, placement coordinates or device IDs are exported.
"""
from math import cos, sin, pi
from pathlib import Path
import bpy
from mathutils import Matrix, Vector

root = Path(__file__).resolve().parents[2] / 'web/features/auxiliary/spatial'
assets = []
# Existing GLBs use Y up with a different front direction in each room.
sources = {
    'environment': {'th_sensor_assembly': 'climate', 'water_probe_assembly': 'leak',
                    'cooling_unit': 'cooler'},
    'security': {'access_controller_assembly': 'access', 'infrared_detector_assembly': 'infrared',
                 'electric_fence_assembly': 'fence'},
    'lighting': {'light_1_assembly': 'lamp'},
    'water': {'level_transmitter_assembly': 'level', 'drain_pump_assembly': 'pump'},
    'monitoring': {'sf6_pressure_assembly': 'density', 'core_clamp_assembly': 'core'},
    'fire': {'smoke_detector_assembly': 'smoke'},
}


class Part:
    """One static vertex-coloured mesh per family, with the origin at its foot."""
    def __init__(self):
        self.vertices, self.faces, self.colors = [], [], []

    def add(self, vertices, faces, colors):
        start = len(self.vertices)
        self.vertices.extend(vertices)
        self.faces.extend(tuple(i + start for i in face) for face in faces)
        self.colors.extend(colors)

    def finish(self, name):
        minimum = Vector(map(min, zip(*self.vertices)))
        maximum = Vector(map(max, zip(*self.vertices)))
        base = (minimum + maximum) / 2
        base.z = minimum.z
        scale = max(maximum - minimum)
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([(v - base) / scale for v in self.vertices], [], self.faces)
        attr = mesh.color_attributes.new('Color', 'BYTE_COLOR', 'CORNER')
        for face, color in zip(mesh.polygons, self.colors):
            for index in face.loop_indices:
                attr.data[index].color = (*color, 1)
        mesh.update()
        obj = bpy.data.objects.new('kit_' + name, mesh)
        bpy.context.collection.objects.link(obj)
        assets.append(obj)


for folder, nodes in sources.items():
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=str(root / folder / 'Scene.glb'))
    imported = set(bpy.data.objects) - before
    bpy.context.view_layer.update()
    for node, name in nodes.items():
        group = next(obj for obj in imported if obj.name.split('.')[0] == node)
        part = Part()
        for obj in [group, *group.children_recursive]:
            if obj.type != 'MESH':
                continue
            mesh = obj.data
            palette = [next(n for n in mat.node_tree.nodes if n.type == 'BSDF_PRINCIPLED')
                       .inputs['Base Color'].default_value[:3] for mat in mesh.materials]
            matrix = obj.matrix_world
            if name in ('cooler', 'fence'):
                matrix = Matrix.Rotation(pi / 2, 4, 'Z') @ matrix
            part.add([matrix @ v.co for v in mesh.vertices],
                     [tuple(f.vertices) for f in mesh.polygons], [palette[f.material_index] for f in mesh.polygons])
        part.finish(name)
    for obj in imported:
        bpy.data.objects.remove(obj, do_unlink=True)


def color(hexcode):
    return tuple((int(hexcode[i:i+2], 16) / 255) ** 2.2 for i in (0, 2, 4))


def prism(center, width, depth, height, paint, sides=4, angle=0, front=False):
    # Local Z is the axis. Front-facing cylinders point out of the faceplate.
    ring = [(cos(i * 2*pi/sides), sin(i * 2*pi/sides)) for i in range(sides)]
    if sides == 4:
        ring = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    rotation = Matrix.Rotation(angle, 3, 'Y') @ Matrix.Rotation(pi/2 if front else 0, 3, 'X')
    vertices = [Vector(center) + rotation @ Vector((x*width/2, y*depth/2, z*height/2))
                for z in (-1, 1) for x, y in ring]
    faces = [tuple(reversed(range(sides))), tuple(range(sides, sides*2))]
    for i in range(sides):
        j = (i+1) % sides
        faces.append((i, j, j+sides, i+sides))
    part.add(vertices, faces, [color(paint)] * len(faces))


steel, silver, light, dark, teal, brass = '436683', 'a0b6c7', 'e3edf1', '142e45', '168fa1', 'efab3b'
for style in ('blower', 'axial', 'jet'):
    part = Part()
    length = {'jet': 1.65, 'blower': .56, 'axial': .39}[style]
    if style == 'blower':
        prism((.48, 0, .89), .45, .54, .51, steel)
        prism((.54, 0, 1.15), .44, .62, .06, silver)
        prism((0, .46, .58), .54, .54, .55, teal, 24, front=True)
    prism((0, 0, .58), 1, 1, length, steel, 32, front=True)
    front = -length / 2
    for y in (front, -front):
        prism((0, y, .58), 1.06, 1.06, .07, silver, 32, front=True)
    prism((0, front-.04, .58), .9, .9, .03, dark, 32, front=True)
    for i in range(8):
        a = i*pi/4
        prism((.25*sin(a), front-.07, .58+.25*cos(a)), .13, .046, .33, silver, angle=a+.28)
        prism((.49*sin(a), front-.045, .58+.49*cos(a)), .042, .042, .028, dark, 8, front=True)
    prism((0, front-.09, .58), .25, .25, .09, brass, 16, front=True)
    for i in (-1, 1):
        prism((i*.32, 0, .14), .09, length, .24, steel)
        prism((i*.32, 0, .035), .23, length+.18, .07, silver)
    part.finish(style)

for style in ('gas', 'gasPanel', 'fencePanel'):
    part = Part()
    prism((0, 0, .5), .84, .29, .96, steel)
    prism((0, -.15, .5), .8, .05, .92, light)
    prism((0, -.19, .67), .64, .05, .32, dark)
    prism((0, -.22, .67), .53, .017, .22, teal)
    for k in range(4):
        prism((k*.14-.21, -.19, .402), .061, .061, .033, brass if k == 3 else steel, 12, front=True)
    if style == 'gas':
        prism((0, 0, -.07), .25, .25, .2, brass, 16)
        for i in range(4):
            prism((0, 0, -.17-.05*i), .24, .24, .035, dark, 16)
    else:
        for i in range(4):
            prism((0, -.18, .14+i*.05), .52, .02, .023, steel)
        if style == 'fencePanel':
            for x in (-.25, .25):
                prism((x, 0, 1.04), .11, .11, .21, brass, 12)
    part.finish(style)

part = Part()
for x in (-.21, .21):
    prism((x, 0, .48), .17, .18, .96, steel)
    prism((x, -.08, .48), .15, .075, .9, dark)
    for z in (.21, .74):
        prism((x, -.13, z), .1, .1, .03, teal, 12, front=True)
part.finish('beam')
part = Part()
for x, w in ((-.12, .27), (.155, .17)):
    prism((x, 0, .31), w, .16, .62, light)
    for z in (.05, .57):
        prism((x, -.082, z), .04, .04, .024, steel, 8, front=True)
    prism((x, -.09, .31), w, .025, .06, teal)
part.finish('contact')
part = Part()
prism((0, 0, .37), .09, .09, .74, steel, 16)
prism((0, 0, .72), .36, .36, .08, silver, 8)
prism((0, 0, .19), .36, .36, .31, brass, 20)
prism((0, 0, .19), .38, .38, .055, dark, 20)
part.finish('float')
part = Part()
prism((0, 0, .64), .068, .068, 1.28, steel, 12)
prism((0, 0, .05), .52, .52, .1, silver, 16)
prism((0, 0, .97), 1.14, .07, .06, silver)
for i in range(6):
    prism((-.43, 0, 1.02+i*.045), .31, .31, .026, light, 20)
prism((.47, 0, 1.11), .21, .21, .25, teal, 16)
for i in range(3):
    a = i*2*pi/3
    for j in range(1, 5):
        prism((j*.07*sin(a), j*.07*cos(a), 1.3), .18 if j==4 else .08, .18 if j==4 else .08,
              .12 if j==4 else .028, dark, 12)
part.finish('weather')

for obj in bpy.context.selected_objects:
    obj.select_set(False)
for obj in assets:
    obj.select_set(True)
bpy.context.view_layer.objects.active = assets[0]
bpy.ops.export_scene.gltf(filepath=str(root / 'devices.glb'), use_selection=True,
                         export_materials='NONE', export_vertex_color='ACTIVE', export_texcoords=False)
print('Exported', len(assets), 'equipment models')
