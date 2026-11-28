# Creates /Game/Materials/M_MarsFade: unlit, translucent, two-sided glow material for fading VFX (explosion spheres).
# Params: "Color" (vector), "Glow" (scalar emissive multiplier), "Opacity" (scalar 0..1). Safe to re-run.
import unreal

MAT_DIR = "/Game/Materials"
NAME = "M_MarsFade"
eal = unreal.EditorAssetLibrary
mel = unreal.MaterialEditingLibrary
full = MAT_DIR + "/" + NAME
if eal.does_asset_exist(full):
    mat = eal.load_asset(full)
    mel.delete_all_material_expressions(mat)
else:
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(NAME, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())

mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
mat.set_editor_property("two_sided", True)

color = mel.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -700, 0)
color.set_editor_property("parameter_name", "Color")
color.set_editor_property("default_value", unreal.LinearColor(1.0, 0.5, 0.1, 1.0))
glow = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -700, 250)
glow.set_editor_property("parameter_name", "Glow")
glow.set_editor_property("default_value", 4.0)
opacity = mel.create_material_expression(mat, unreal.MaterialExpressionScalarParameter, -700, 450)
opacity.set_editor_property("parameter_name", "Opacity")
opacity.set_editor_property("default_value", 1.0)
mult = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -350, 150)
mel.connect_material_expressions(color, "", mult, "A")
mel.connect_material_expressions(glow, "", mult, "B")
# Emissive is HDR (Glow > 1), so fading only the coverage leaves Color*Glow*Opacity above 1 (fully saturated) until the
# very end. Scale the emission by Opacity too so the brightness itself fades away.
fade = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -150, 250)
mel.connect_material_expressions(mult, "", fade, "A")
mel.connect_material_expressions(opacity, "", fade, "B")
mel.connect_material_property(fade, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
mel.connect_material_property(opacity, "", unreal.MaterialProperty.MP_OPACITY)
mel.recompile_material(mat)
eal.save_loaded_asset(mat)
unreal.log("mars_fade_material: material ok: " + full)