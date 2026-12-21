"""Orthographic front render of the CrossPad model, for compose.py.

    blender -b --factory-startup --python render_glb.py -- <crosspad.glb> <out.png>

The model is the assembly of the rev 2.x enclosure (millimetres, the front
face towards -Y here, up = +Z, origin at the centre of the four corner
screws). It is not part of this repository; only the picture made from it is.
The canvas is the simulator's window at SS times its size, placed so that the
panel's active area (46.75 x 35.06 mm) lands on the LCD container's pixels.
"""
import bpy, sys, math, mathutils, re
import os
sys.path.insert(0, os.path.dirname(__file__))
import geometry as g

glb, out = sys.argv[sys.argv.index('--') + 1:][:2]
SS = 3
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
sc = bpy.context.scene

def lin(h):
    def c(v):
        v /= 255
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    return (c((h >> 16) & 255), c((h >> 8) & 255), c(h & 255), 1)

def mat(name, color, rough, metal=0.0, spec=0.5):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes['Principled BSDF']
    b.inputs['Base Color'].default_value = lin(color)
    b.inputs['Roughness'].default_value = rough
    b.inputs['Metallic'].default_value = metal
    b.inputs['Specular IOR Level'].default_value = spec
    return m

purple = mat('purple', 0x441775, 0.55, 0, 0.2)     # purple solder mask
silk   = mat('silk',   0xf2f0f5, 0.6,  0, 0.2)
edge   = mat('edge',   0x2e1150, 0.5,  0, 0.3)     # routed board edge
black  = mat('glass',  0x040405, 0.35, 0, 0.08)
metal  = mat('metal',  0xc6c6cc, 0.38, 1.0)
pads   = mat('pads',   0xdcdce0, 0.55, 0, 0.3)     # translucent silicone, unlit
button = mat('button', 0x9a9aa2, 0.4,  0.8)
wall   = mat('wall',   0x35145c, 0.6,  0, 0.2)

objs = [o for o in sc.objects if o.type == 'MESH']

def part(o):
    return re.sub(r'__\d+.*$', '', o.name)

def override(o, m):
    o.data.materials.clear()
    o.data.materials.append(m)
    for p in o.data.polygons:
        p.material_index = 0

def board_material(m):
    c = m.node_tree.nodes['Principled BSDF'].inputs['Base Color'].default_value
    if c[0] > 0.8 and c[1] > 0.8:
        return silk
    if c[0] > 0.1 and c[1] > 0.1:
        return edge                                 # bare FR4
    return purple

for o in objs:
    p = part(o)
    if p in ('front_plate', 'top_LCD', 'backplate'):
        for slot in o.material_slots:
            slot.material = board_material(slot.material)
    elif p.startswith('standoff'):
        override(o, metal)
    elif p.startswith(('wall_', 'front_', 'back_', 'lcd_support')):
        override(o, wall)
    elif p == 'rubber_pads':
        override(o, pads)
    elif p in ('screen_glass', 'screen_active', 'screen_body'):
        override(o, black)
    elif p == 'pwr_button':
        override(o, button)
    # The knob turns and the card comes and goes: the simulator draws both. The
    # model's screws have round heads; the device's are flat, flush with the
    # boards, so compose.py paints those in front and the side ones do not show.
    o.hide_render = p in ('encoder_knob', 'microsd_card') or 'screw' in p

ppmm = g.PPMM
w, h = g.WIN_W * SS, g.WIN_H * SS
cam = bpy.data.cameras.new('c')
cam.type = 'ORTHO'
cam.ortho_scale = max(w, h) / (ppmm * SS)
co = bpy.data.objects.new('c', cam)
sc.collection.objects.link(co)
cx, cy = g.model_xy(g.WIN_W / 2, g.WIN_H / 2)
co.location = (cx, -500, cy)
co.rotation_euler = (math.pi / 2, 0, 0)
sc.camera = co

def sun(dx, dy, dz, strength, angle):
    l = bpy.data.lights.new('s', 'SUN')
    l.energy, l.angle = strength, math.radians(angle)
    o = bpy.data.objects.new('s', l)
    sc.collection.objects.link(o)
    o.rotation_euler = mathutils.Vector((dx, dy, dz)).to_track_quat('Z', 'Y').to_euler()

sun(-0.45, -1.0, 0.7, 1.8, 40)      # key, from the upper left
sun(0.8, -0.7, -0.2, 0.45, 70)
world = bpy.data.worlds.new('w')
sc.world = world
world.use_nodes = True
bg = world.node_tree.nodes['Background']
bg.inputs['Color'].default_value = (0.75, 0.77, 0.82, 1)
bg.inputs['Strength'].default_value = 0.55

sc.render.engine = 'CYCLES'
sc.cycles.device = 'CPU'
sc.cycles.samples = 48
sc.cycles.use_denoising = True
sc.render.film_transparent = True
sc.view_settings.view_transform = 'Standard'
sc.render.resolution_x, sc.render.resolution_y = w, h
sc.render.image_settings.file_format = 'PNG'
sc.render.image_settings.color_mode = 'RGBA'
sc.render.filepath = out
bpy.ops.render.render(write_still=True)
