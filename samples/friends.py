# b3D --python samples/friends.py --save friends.b3d    (then open it and press the space bar)
# Two friends on a small island, one of them waves. Written with Blender's bpy; human_add is b3D's own.
import bpy, math
from mathutils import Vector
for o in list(bpy.data.objects): bpy.data.objects.remove(o, do_unlink=True)
def mat(n,c,r=.5,m=0):
    x=bpy.data.materials.new(n); x.use_nodes=True; b=x.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value=(*c,1); b.inputs["Roughness"].default_value=r; b.inputs["Metallic"].default_value=m; return x
def give(m,name):
    o=bpy.context.active_object; o.name=name; o.data.materials.append(m); return o
bpy.ops.mesh.primitive_cylinder_add(vertices=64,radius=2.2,depth=.2,location=(0,0,-.1)); o=give(mat("Grass",(.13,.42,.1),.8),"Ground")
b=o.modifiers.new("Bevel","BEVEL"); b.width=.05; b.segments=3
bpy.ops.mesh.primitive_plane_add(size=40,location=(0,0,-.2)); give(mat("Backdrop",(.25,.6,.85),.9),"Backdrop")
bpy.ops.object.human_add(location=(-.55,-.35,0),hair="twin",pose="wave",face="smile",outfit="dress",motion="wave")
bpy.ops.object.human_add(location=(.55,-.35,0),hair="short",pose="stand",face="wink")
bark,leaf=mat("Bark",(.33,.2,.12),.8),mat("Blossom",(.9,.25,.42),.7)
bpy.ops.mesh.primitive_cylinder_add(vertices=12,radius=.1,depth=1.3,location=(1.35,.7,.65)); give(bark,"Trunk")
for i,(x,y,z,r) in enumerate([(1.35,.7,1.6,.6),(1.0,.6,1.35,.38),(1.75,.75,1.4,.42)]):
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=3,radius=r,location=(x,y,z)); give(leaf,"Blossom"); bpy.ops.object.shade_smooth()
bpy.ops.object.text_add(location=(-.95,-1.35,.02),rotation=(math.pi/2,0,0)); t=bpy.context.object; t.data.body="ゆきうさぎ"; t.data.size=.42; t.data.extrude=.05; t.data.bevel_depth=.008; t.data.materials.append(mat("Gold",(.95,.62,.2),.25,1)); t.name="Sign"
bpy.ops.object.light_add(type="SUN",rotation=(.7,.25,.5)); bpy.context.object.data.energy=3.5; bpy.context.object.data.angle=.12
bpy.ops.object.light_add(type="AREA",location=(-3,-3,3)); a=bpy.context.object; a.data.energy=120; a.data.size=2; a.rotation_euler=(Vector((0,0,.7))-a.location).to_track_quat("-Z","Y").to_euler()
bpy.ops.object.camera_add(location=(-.6,-7.0,1.9)); c=bpy.context.object; c.rotation_euler=(Vector((0,.1,.85))-c.location).to_track_quat("-Z","Y").to_euler(); c.data.lens=48; bpy.context.scene.camera=c
w=bpy.context.scene.world; w.use_nodes=True; w.node_tree.nodes["Background"].inputs[0].default_value=(.45,.7,1,1); w.node_tree.nodes["Background"].inputs[1].default_value=.35
bpy.context.scene.render.resolution_x=1280; bpy.context.scene.render.resolution_y=720; bpy.context.scene.frame_end=96
