"""Build supplementary, vertex-coloured subsystem objects in Blender 5.3.

Run in an empty Blender via MCP or blender --background --factory-startup
--python tools/dev/build_auxiliary_scene_kit.py. Each model faces -Y; its
origin is at the foot, and its longest side is one unit. No station data.
"""
from math import pi, cos, sin
from pathlib import Path
import bpy
from mathutils import Vector, Matrix

out = Path(__file__).resolve().parents[2] / 'web/features/auxiliary/spatial/scene-kit.glb'
vertices, faces, colors, models = [], [], [], []
ink, navy, steel, silver = '122839', '235475', '587788', 'b0c5d0'
snow, ice, teal, amber, red = 'eff6f8', '8aeaff', '12958e', 'ffb83e', 'dc442e'


def color(hexcode):
    return tuple((int(hexcode[i:i+2], 16)/255)**2.2 for i in (0, 2, 4)) + (1,)


def solid(pos, size, paint, n=4, face=False, tilt=0, bevel=.0):
    x, y, z = (s/2 for s in size)
    if n == 4:
        ring = [(-x, -y), (x, -y), (x, y), (-x, y)]
    else:
        ring = [(x*cos(i*2*pi/n), y*sin(i*2*pi/n)) for i in range(n)]
    r = Matrix.Rotation(tilt, 3, 'Y') @ Matrix.Rotation(pi/2 if face else 0, 3, 'X')
    levels = [(-z, 1), (z, 1)]
    if bevel:
        levels = [(-z, .91), (-z+bevel, 1), (z-bevel, 1), (z, .91)]
    start = len(vertices)
    for h, f in levels:
        vertices.extend(Vector(pos)+r@Vector((a*f, b*f, h)) for a, b in ring)
    last = len(vertices)-n
    faces.extend([list(reversed(range(start, start+n))), list(range(last, last+n))])
    for base in range(start, last, n):
        for i in range(n):
            j = (i+1) % n
            faces.append([base+i, base+j, base+j+n, base+i+n])
    colors.extend([color(paint)]*(2+(len(levels)-1)*n))


def dial(x, y, z, diameter, depth, paint, n=48):
    solid((x, y, z), (diameter, diameter, depth), paint, n, True)


def finish(name):
    low = Vector(map(min, zip(*vertices)))
    high = Vector(map(max, zip(*vertices)))
    center = (low+high)/2
    center.z = low.z
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([(v-center)/max(high-low) for v in vertices], [], faces)
    attr = mesh.color_attributes.new('Paint', 'BYTE_COLOR', 'CORNER')
    for poly, rgba in zip(mesh.polygons, colors):
        for index in poly.loop_indices:
            attr.data[index].color = rgba
    mesh.update()
    obj = bpy.data.objects.new('kit_'+name, mesh)
    bpy.context.collection.objects.link(obj)
    models.append(obj)
    vertices.clear()
    faces.clear()
    colors.clear()


# Gas density relay with armoured contact enclosure, flange and graduated face.
solid((0, 0, .36), (.51, .51, .44), navy, 32, bevel=.035)
for h, r, c in [(.065, .48, steel), (.16, .29, amber), (.26, .47, silver)]:
    solid((0, 0, h), (r, r, .11), c, 8)
for y, r, depth, c in [(.04, 1, .36, steel), (-.14, .99, .12, silver),
                        (-.21, .9, .04, ink), (-.233, .841, .02, snow)]:
    dial(0, y, .89, r, depth, c)
for i in range(39):
    a = (i-19)*.12
    solid((.358*sin(a), -.25, .89+.358*cos(a)), (.031, .015, .076 if i%4 == 0 else .045),
          red if i < 6 else amber if i < 10 else teal if i < 33 else ink, tilt=a)
solid((0, -.251, .702), (.264, .022, .082), navy)
dial(0, -.28, .89, .12, .068, ink)
solid((-.072, -.3, 1.01), (.032, .018, .354), red, tilt=-.53)
solid((.53, 0, .86), (.19, .24, .34), navy, bevel=.025)
for i in range(3):
    solid((.527, 0, .56+i*.04), (.125, .125, .035), silver, 12)
finish('relay')

# Dual-technology intrusion detector, segmented Fresnel lens and radar window.
solid((0, .085, .49), (.54, .19, .86), steel, bevel=.042)
solid((0, -.036, .5), (.615, .29, 1), snow, bevel=.085)
solid((0, -.198, .73), (.385, .046, .19), ink, bevel=.018)
dial(0, -.23, .732, .114, .038, teal, 24)
for i in range(8):
    solid((0, -.188-.043*sin(pi*i/7), .167+i*.052), (.443, .085, .047), 'adcbd8' if i%2 else 'd3e6ee')
solid((0, -.193, .904), (.105, .02, .031), amber)
finish('dual')

# Slim wall reader, separate from the access control cabinet.
solid((0, 0, .5), (.556, .183, 1), steel, bevel=.05)
solid((0, -.099, .5), (.509, .072, .954), ink, bevel=.043)
solid((0, -.14, .758), (.377, .018, .222), teal)
solid((0, -.155, .755), (.24, .013, .044), ice)
for i in range(3):
    for j in range(4):
        solid(((i-1)*.139, -.151, .159+j*.115), (.112, .025, .089), silver if j else amber)
finish('reader')

# Split indoor air conditioner with angled discharge vanes.
solid((0, 0, .196), (1.18, .337, .38), 'c4d4dd', bevel=.04)
solid((0, -.118, .223), (1.17, .178, .309), snow, bevel=.038)
solid((0, -.184, .073), (1.046, .065, .105), ink)
for i in range(3):
    solid((0, -.217, .04+i*.033), (1.018, .08, .012), silver)
for i in range(19):
    solid(((i-9)*.055, .04, .39), (.03, .151, .017), steel)
solid((.413, -.212, .231), (.138, .02, .056), navy)
solid((.413, -.226, .231), (.072, .015, .02), ice)
finish('indoor')

# Sump pump with motor fins, lifting handle, strainer and discharge flange.
for h, d, height, paint in [(.064, .59, .12, ink), (.195, .61, .144, navy),
                             (.36, .65, .23, teal), (.488, .581, .06, silver),
                             (.745, .486, .465, navy), (1.012, .53, .117, teal)]:
    solid((0, 0, h), (d, d, height), paint, 32, bevel=.018)
for i in range(18):
    a = i*pi/9
    solid((.235*cos(a), .235*sin(a), .743), (.065, .065, .4), steel, 8)
    solid((.302*cos(a), .302*sin(a), .185), (.052, .052, .11), ink, 8)
solid((.333, 0, .343), (.421, .22, .22), teal)
solid((.46, 0, .497), (.236, .236, .354), navy, 20)
solid((.46, 0, .688), (.346, .346, .065), silver, 24)
solid((.46, 0, .724), (.162, .162, .022), ink, 20)
for s in [-1, 1]:
    solid((.147*s, 0, 1.121), (.055, .067, .15), amber)
solid((0, 0, 1.192), (.347, .069, .061), amber)
finish('sump')

# Twin emergency lighting heads and battery housing.
solid((0, 0, .165), (.84, .239, .325), snow, bevel=.028)
solid((0, -.127, .172), (.293, .028, .154), teal)
for side in [-1, 1]:
    u = side*.275
    solid((u, 0, .371), (.061, .071, .158), steel)
    for y, r, d, c in [(0, .367, .222, silver), (-.11, .348, .041, navy), (-.139, .296, .022, snow)]:
        dial(u, y, .573, r, d, c)
    for i in range(6):
        dial(u+.096*cos(pi*i/3), -.156, .573+.096*sin(pi*i/3), .051, .018, 'ffe3a4', 12)
finish('emergency')

# Freestanding DIN instrument support for small devices in schematic rooms.
solid((0, 0, .045), (.72, .47, .09), navy, bevel=.018)
solid((0, .092, .446), (.135, .146, .83), steel)
solid((0, -.003, .88), (.763, .523, .076), silver, bevel=.018)
solid((0, -.264, .879), (.532, .018, .034), teal)
for side in [-1, 1]:
    for k in [-1, 1]:
        solid((side*.28, k*.166, .096), (.056, .056, .029), silver, 8)
finish('support')

for obj in bpy.context.selected_objects:
    obj.select_set(False)
for obj in models:
    obj.select_set(True)
bpy.context.view_layer.objects.active = models[0]
bpy.ops.export_scene.gltf(filepath=str(out), use_selection=True,
                         export_materials='NONE', export_vertex_color='ACTIVE', export_texcoords=False)
print('Scene kit:', len(models), 'objects', out.stat().st_size, 'bytes')
