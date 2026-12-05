// The methods a language's own types have (see builtins.h). Not in Kognit:
// written for PlasmaLLM (docs/code-map.md).
//
// Each table is method -> the types that have it, sorted by method, the types
// in the order a reader meets them most. Godot's, Python's and JavaScript's
// were read from the installed engine and runtimes, never typed by hand, by
// gen_tables.py, next to this file (Godot 4.7.2's `godot
// --dump-extension-api`, its builtin_classes; Python 3.14's dir(); Node 26's
// prototypes); run it again for a newer one. The C++, Kotlin/Java and C#
// tables are short lists of the commonest by hand.
//
// Left out on purpose: Object's methods and Node's in Godot, and
// toString/toLocaleString/valueOf in JavaScript, since a class overriding one
// of those is another case (calledforyou.h); Python's __dunder__ names
// (likewise); JavaScript's old String HTML methods (anchor, big, blink…),
// which nobody calls.

#include "builtins.h"

#include <QStringList>
#include <QStringTokenizer>
#include <QStringView>

#include <iterator>

using namespace Qt::StringLiterals;

namespace Builtins
{

namespace
{

// A method's name, and the types that have one of that name, by spaces.
struct Shared {
    QLatin1StringView method;
    QLatin1StringView types;
};

// ---- Godot (GDScript) ------------------------------------------------

// The methods of Godot's built-in types (Array, Dictionary, String,
// Vector2…): from Godot 4.7.2's extension_api.json, builtin_classes. Its
// String has no `size` (it has `length`).
constexpr Shared GODOT[] = {
    {"abs"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i Rect2 Rect2i AABB"_L1}, {"affine_inverse"_L1, "Transform2D Transform3D"_L1},
    {"all"_L1, "Array"_L1}, {"angle"_L1, "Vector2"_L1}, {"angle_to"_L1, "Vector2 Vector3 Quaternion"_L1}, {"angle_to_point"_L1, "Vector2"_L1},
    {"any"_L1, "Array"_L1},
    {"append"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"append_array"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"aspect"_L1, "Vector2 Vector2i"_L1}, {"assign"_L1, "Array Dictionary"_L1}, {"back"_L1, "Array"_L1}, {"basis_xform"_L1, "Transform2D"_L1},
    {"basis_xform_inv"_L1, "Transform2D"_L1}, {"begins_with"_L1, "String StringName"_L1}, {"bezier_derivative"_L1, "Vector2 Vector3"_L1},
    {"bezier_interpolate"_L1, "Vector2 Vector3"_L1}, {"bigrams"_L1, "String StringName"_L1}, {"bin_to_int"_L1, "String StringName"_L1},
    {"bind"_L1, "Callable"_L1}, {"bindv"_L1, "Callable"_L1}, {"blend"_L1, "Color"_L1}, {"bounce"_L1, "Vector2 Vector3"_L1},
    {"bsearch"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"bsearch_custom"_L1, "Array"_L1}, {"bswap16"_L1, "PackedByteArray"_L1}, {"bswap32"_L1, "PackedByteArray"_L1},
    {"bswap64"_L1, "PackedByteArray"_L1}, {"c_escape"_L1, "String StringName"_L1}, {"c_unescape"_L1, "String StringName"_L1},
    {"call"_L1, "Callable"_L1}, {"call_deferred"_L1, "Callable"_L1}, {"callv"_L1, "Callable"_L1}, {"capitalize"_L1, "String StringName"_L1},
    {"casecmp_to"_L1, "String StringName"_L1}, {"ceil"_L1, "Vector2 Vector3 Vector4"_L1}, {"chr"_L1, "String"_L1},
    {"clamp"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i Color"_L1}, {"clampf"_L1, "Vector2 Vector3 Vector4"_L1},
    {"clampi"_L1, "Vector2i Vector3i Vector4i"_L1},
    {"clear"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"compress"_L1, "PackedByteArray"_L1}, {"connect"_L1, "Signal"_L1}, {"contains"_L1, "String StringName"_L1},
    {"containsn"_L1, "String StringName"_L1},
    {"count"_L1, "Array String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"countn"_L1, "String StringName"_L1}, {"create"_L1, "Callable"_L1}, {"create_depth_correction"_L1, "Projection"_L1},
    {"create_fit_aabb"_L1, "Projection"_L1}, {"create_for_hmd"_L1, "Projection"_L1}, {"create_frustum"_L1, "Projection"_L1},
    {"create_frustum_aspect"_L1, "Projection"_L1}, {"create_light_atlas_rect"_L1, "Projection"_L1}, {"create_orthogonal"_L1, "Projection"_L1},
    {"create_orthogonal_aspect"_L1, "Projection"_L1}, {"create_perspective"_L1, "Projection"_L1}, {"create_perspective_hmd"_L1, "Projection"_L1},
    {"cross"_L1, "Vector2 Vector3"_L1}, {"cubic_interpolate"_L1, "Vector2 Vector3 Vector4"_L1},
    {"cubic_interpolate_in_time"_L1, "Vector2 Vector3 Vector4"_L1}, {"darkened"_L1, "Color"_L1}, {"decode_double"_L1, "PackedByteArray"_L1},
    {"decode_float"_L1, "PackedByteArray"_L1}, {"decode_half"_L1, "PackedByteArray"_L1}, {"decode_s16"_L1, "PackedByteArray"_L1},
    {"decode_s32"_L1, "PackedByteArray"_L1}, {"decode_s64"_L1, "PackedByteArray"_L1}, {"decode_s8"_L1, "PackedByteArray"_L1},
    {"decode_u16"_L1, "PackedByteArray"_L1}, {"decode_u32"_L1, "PackedByteArray"_L1}, {"decode_u64"_L1, "PackedByteArray"_L1},
    {"decode_u8"_L1, "PackedByteArray"_L1}, {"decode_var"_L1, "PackedByteArray"_L1}, {"decode_var_size"_L1, "PackedByteArray"_L1},
    {"decompress"_L1, "PackedByteArray"_L1}, {"decompress_dynamic"_L1, "PackedByteArray"_L1}, {"dedent"_L1, "String StringName"_L1},
    {"determinant"_L1, "Basis Transform2D Projection"_L1}, {"direction_to"_L1, "Vector2 Vector3 Vector4"_L1}, {"disconnect"_L1, "Signal"_L1},
    {"distance_squared_to"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1},
    {"distance_to"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i Plane"_L1}, {"dot"_L1, "Vector2 Vector3 Vector4 Quaternion"_L1},
    {"duplicate"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"duplicate_deep"_L1, "Array Dictionary"_L1}, {"emit"_L1, "Signal"_L1}, {"encloses"_L1, "Rect2 Rect2i AABB"_L1},
    {"encode_double"_L1, "PackedByteArray"_L1}, {"encode_float"_L1, "PackedByteArray"_L1}, {"encode_half"_L1, "PackedByteArray"_L1},
    {"encode_s16"_L1, "PackedByteArray"_L1}, {"encode_s32"_L1, "PackedByteArray"_L1}, {"encode_s64"_L1, "PackedByteArray"_L1},
    {"encode_s8"_L1, "PackedByteArray"_L1}, {"encode_u16"_L1, "PackedByteArray"_L1}, {"encode_u32"_L1, "PackedByteArray"_L1},
    {"encode_u64"_L1, "PackedByteArray"_L1}, {"encode_u8"_L1, "PackedByteArray"_L1}, {"encode_var"_L1, "PackedByteArray"_L1},
    {"ends_with"_L1, "String StringName"_L1},
    {"erase"_L1, "Array Dictionary String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"exp"_L1, "Quaternion"_L1}, {"expand"_L1, "Rect2 Rect2i AABB"_L1}, {"filecasecmp_to"_L1, "String StringName"_L1},
    {"filenocasecmp_to"_L1, "String StringName"_L1},
    {"fill"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"filter"_L1, "Array"_L1},
    {"find"_L1, "Array String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"find_custom"_L1, "Array"_L1}, {"find_key"_L1, "Dictionary"_L1}, {"findn"_L1, "String StringName"_L1}, {"flipped_y"_L1, "Projection"_L1},
    {"floor"_L1, "Vector2 Vector3 Vector4"_L1}, {"format"_L1, "String StringName"_L1}, {"from_angle"_L1, "Vector2"_L1},
    {"from_euler"_L1, "Quaternion Basis"_L1}, {"from_hsv"_L1, "Color"_L1}, {"from_ok_hsl"_L1, "Color"_L1}, {"from_rgba8"_L1, "Color"_L1},
    {"from_rgbe9995"_L1, "Color"_L1}, {"from_scale"_L1, "Basis"_L1}, {"from_string"_L1, "Color"_L1}, {"front"_L1, "Array"_L1},
    {"get"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"get_angle"_L1, "Quaternion"_L1}, {"get_area"_L1, "Rect2 Rect2i"_L1}, {"get_argument_count"_L1, "Callable"_L1},
    {"get_as_property_path"_L1, "NodePath"_L1}, {"get_aspect"_L1, "Projection"_L1}, {"get_axis"_L1, "Quaternion"_L1},
    {"get_base_dir"_L1, "String StringName"_L1}, {"get_basename"_L1, "String StringName"_L1}, {"get_bound_arguments"_L1, "Callable"_L1},
    {"get_bound_arguments_count"_L1, "Callable"_L1}, {"get_center"_L1, "Rect2 Rect2i Plane AABB"_L1}, {"get_concatenated_names"_L1, "NodePath"_L1},
    {"get_concatenated_subnames"_L1, "NodePath"_L1}, {"get_connections"_L1, "Signal"_L1}, {"get_endpoint"_L1, "AABB"_L1},
    {"get_euler"_L1, "Quaternion Basis"_L1}, {"get_extension"_L1, "String StringName"_L1}, {"get_far_plane_half_extents"_L1, "Projection"_L1},
    {"get_file"_L1, "String StringName"_L1}, {"get_fov"_L1, "Projection"_L1}, {"get_fovy"_L1, "Projection"_L1}, {"get_id"_L1, "RID"_L1},
    {"get_lod_multiplier"_L1, "Projection"_L1}, {"get_longest_axis"_L1, "AABB"_L1}, {"get_longest_axis_index"_L1, "AABB"_L1},
    {"get_longest_axis_size"_L1, "AABB"_L1}, {"get_luminance"_L1, "Color"_L1}, {"get_method"_L1, "Callable"_L1},
    {"get_name"_L1, "NodePath Signal"_L1}, {"get_name_count"_L1, "NodePath"_L1}, {"get_object"_L1, "Callable Signal"_L1},
    {"get_object_id"_L1, "Callable Signal"_L1}, {"get_or_add"_L1, "Dictionary"_L1}, {"get_origin"_L1, "Transform2D"_L1},
    {"get_pixels_per_meter"_L1, "Projection"_L1}, {"get_projection_plane"_L1, "Projection"_L1}, {"get_rotation"_L1, "Transform2D"_L1},
    {"get_rotation_quaternion"_L1, "Basis"_L1}, {"get_scale"_L1, "Basis Transform2D"_L1}, {"get_shortest_axis"_L1, "AABB"_L1},
    {"get_shortest_axis_index"_L1, "AABB"_L1}, {"get_shortest_axis_size"_L1, "AABB"_L1}, {"get_skew"_L1, "Transform2D"_L1},
    {"get_slice"_L1, "String StringName"_L1}, {"get_slice_count"_L1, "String StringName"_L1}, {"get_slicec"_L1, "String StringName"_L1},
    {"get_string_from_ascii"_L1, "PackedByteArray"_L1}, {"get_string_from_multibyte_char"_L1, "PackedByteArray"_L1},
    {"get_string_from_utf16"_L1, "PackedByteArray"_L1}, {"get_string_from_utf32"_L1, "PackedByteArray"_L1},
    {"get_string_from_utf8"_L1, "PackedByteArray"_L1}, {"get_string_from_wchar"_L1, "PackedByteArray"_L1}, {"get_subname"_L1, "NodePath"_L1},
    {"get_subname_count"_L1, "NodePath"_L1}, {"get_support"_L1, "Rect2 AABB"_L1}, {"get_typed_builtin"_L1, "Array"_L1},
    {"get_typed_class_name"_L1, "Array"_L1}, {"get_typed_key_builtin"_L1, "Dictionary"_L1}, {"get_typed_key_class_name"_L1, "Dictionary"_L1},
    {"get_typed_key_script"_L1, "Dictionary"_L1}, {"get_typed_script"_L1, "Array"_L1}, {"get_typed_value_builtin"_L1, "Dictionary"_L1},
    {"get_typed_value_class_name"_L1, "Dictionary"_L1}, {"get_typed_value_script"_L1, "Dictionary"_L1},
    {"get_unbound_arguments_count"_L1, "Callable"_L1}, {"get_viewport_half_extents"_L1, "Projection"_L1}, {"get_volume"_L1, "AABB"_L1},
    {"get_z_far"_L1, "Projection"_L1}, {"get_z_near"_L1, "Projection"_L1}, {"grow"_L1, "Rect2 Rect2i AABB"_L1},
    {"grow_individual"_L1, "Rect2 Rect2i"_L1}, {"grow_side"_L1, "Rect2 Rect2i"_L1},
    {"has"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"has_all"_L1, "Dictionary"_L1}, {"has_area"_L1, "Rect2 Rect2i"_L1}, {"has_connections"_L1, "Signal"_L1},
    {"has_encoded_var"_L1, "PackedByteArray"_L1}, {"has_point"_L1, "Rect2 Rect2i Plane AABB"_L1}, {"has_surface"_L1, "AABB"_L1},
    {"has_volume"_L1, "AABB"_L1}, {"hash"_L1, "Array Dictionary String StringName NodePath Callable"_L1}, {"hex"_L1, "Color"_L1},
    {"hex64"_L1, "Color"_L1}, {"hex_decode"_L1, "String StringName"_L1}, {"hex_encode"_L1, "PackedByteArray"_L1},
    {"hex_to_int"_L1, "String StringName"_L1}, {"html"_L1, "Color"_L1}, {"html_is_valid"_L1, "Color"_L1}, {"humanize_size"_L1, "String"_L1},
    {"indent"_L1, "String StringName"_L1},
    {"insert"_L1, "Array String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"interpolate_with"_L1, "Transform2D Transform3D"_L1}, {"intersect_3"_L1, "Plane"_L1}, {"intersection"_L1, "Rect2 Rect2i AABB"_L1},
    {"intersects"_L1, "Rect2 Rect2i AABB"_L1}, {"intersects_plane"_L1, "AABB"_L1}, {"intersects_ray"_L1, "Plane AABB"_L1},
    {"intersects_segment"_L1, "Plane AABB"_L1}, {"inverse"_L1, "Vector3 Vector4 Quaternion Basis Transform2D Transform3D Projection"_L1},
    {"inverted"_L1, "Color"_L1}, {"is_absolute"_L1, "NodePath"_L1}, {"is_absolute_path"_L1, "String StringName"_L1},
    {"is_conformal"_L1, "Basis Transform2D"_L1}, {"is_connected"_L1, "Signal"_L1}, {"is_custom"_L1, "Callable"_L1},
    {"is_empty"_L1, "Array Dictionary String StringName NodePath PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"is_equal_approx"_L1, "Vector2 Vector3 Vector4 Color Rect2 Quaternion Basis Transform2D Transform3D Plane AABB"_L1},
    {"is_finite"_L1, "Vector2 Vector3 Vector4 Rect2 Quaternion Basis Transform2D Transform3D Plane AABB"_L1},
    {"is_normalized"_L1, "Vector2 Vector3 Vector4 Quaternion"_L1}, {"is_null"_L1, "Callable Signal"_L1}, {"is_orthogonal"_L1, "Projection"_L1},
    {"is_orthonormal"_L1, "Basis"_L1}, {"is_point_over"_L1, "Plane"_L1}, {"is_read_only"_L1, "Array Dictionary"_L1},
    {"is_relative_path"_L1, "String StringName"_L1}, {"is_same_typed"_L1, "Array Dictionary"_L1}, {"is_same_typed_key"_L1, "Dictionary"_L1},
    {"is_same_typed_value"_L1, "Dictionary"_L1}, {"is_standard"_L1, "Callable"_L1}, {"is_subsequence_of"_L1, "String StringName"_L1},
    {"is_subsequence_ofn"_L1, "String StringName"_L1}, {"is_typed"_L1, "Array Dictionary"_L1}, {"is_typed_key"_L1, "Dictionary"_L1},
    {"is_typed_value"_L1, "Dictionary"_L1}, {"is_valid"_L1, "Callable RID"_L1}, {"is_valid_ascii_identifier"_L1, "String StringName"_L1},
    {"is_valid_filename"_L1, "String StringName"_L1}, {"is_valid_float"_L1, "String StringName"_L1},
    {"is_valid_hex_number"_L1, "String StringName"_L1}, {"is_valid_html_color"_L1, "String StringName"_L1},
    {"is_valid_identifier"_L1, "String StringName"_L1}, {"is_valid_int"_L1, "String StringName"_L1},
    {"is_valid_ip_address"_L1, "String StringName"_L1}, {"is_valid_unicode_identifier"_L1, "String StringName"_L1},
    {"is_zero_approx"_L1, "Vector2 Vector3 Vector4"_L1}, {"jitter_offseted"_L1, "Projection"_L1}, {"join"_L1, "String StringName"_L1},
    {"json_escape"_L1, "String StringName"_L1}, {"keys"_L1, "Dictionary"_L1}, {"left"_L1, "String StringName"_L1},
    {"length"_L1, "String StringName Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i Quaternion"_L1},
    {"length_squared"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i Quaternion"_L1}, {"lerp"_L1, "Vector2 Vector3 Vector4 Color"_L1},
    {"lightened"_L1, "Color"_L1}, {"limit_length"_L1, "Vector2 Vector3"_L1}, {"linear_to_srgb"_L1, "Color"_L1}, {"log"_L1, "Quaternion"_L1},
    {"looking_at"_L1, "Basis Transform2D Transform3D"_L1}, {"lpad"_L1, "String StringName"_L1}, {"lstrip"_L1, "String StringName"_L1},
    {"make_read_only"_L1, "Array Dictionary"_L1}, {"map"_L1, "Array"_L1}, {"match"_L1, "String StringName"_L1},
    {"matchn"_L1, "String StringName"_L1}, {"max"_L1, "Array Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1},
    {"max_axis_index"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1}, {"maxf"_L1, "Vector2 Vector3 Vector4"_L1},
    {"maxi"_L1, "Vector2i Vector3i Vector4i"_L1}, {"md5_buffer"_L1, "String StringName"_L1}, {"md5_text"_L1, "String StringName"_L1},
    {"merge"_L1, "Dictionary Rect2 Rect2i AABB"_L1}, {"merged"_L1, "Dictionary"_L1},
    {"min"_L1, "Array Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1},
    {"min_axis_index"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1}, {"minf"_L1, "Vector2 Vector3 Vector4"_L1},
    {"mini"_L1, "Vector2i Vector3i Vector4i"_L1}, {"move_toward"_L1, "Vector2 Vector3"_L1}, {"naturalcasecmp_to"_L1, "String StringName"_L1},
    {"naturalnocasecmp_to"_L1, "String StringName"_L1}, {"nocasecmp_to"_L1, "String StringName"_L1},
    {"normalized"_L1, "Vector2 Vector3 Vector4 Quaternion Plane"_L1}, {"num"_L1, "String"_L1}, {"num_int64"_L1, "String"_L1},
    {"num_scientific"_L1, "String"_L1}, {"num_uint64"_L1, "String"_L1}, {"octahedron_decode"_L1, "Vector3"_L1},
    {"octahedron_encode"_L1, "Vector3"_L1}, {"orthogonal"_L1, "Vector2"_L1}, {"orthonormalized"_L1, "Basis Transform2D Transform3D"_L1},
    {"outer"_L1, "Vector3"_L1}, {"pad_decimals"_L1, "String StringName"_L1}, {"pad_zeros"_L1, "String StringName"_L1},
    {"path_join"_L1, "String StringName"_L1}, {"perspective_znear_adjusted"_L1, "Projection"_L1}, {"pick_random"_L1, "Array"_L1},
    {"pop_at"_L1, "Array"_L1}, {"pop_back"_L1, "Array"_L1}, {"pop_front"_L1, "Array"_L1}, {"posmod"_L1, "Vector2 Vector3 Vector4"_L1},
    {"posmodv"_L1, "Vector2 Vector3 Vector4"_L1}, {"project"_L1, "Vector2 Vector3 Plane"_L1},
    {"push_back"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"push_front"_L1, "Array"_L1}, {"recursive_equal"_L1, "Dictionary"_L1}, {"reduce"_L1, "Array"_L1}, {"reflect"_L1, "Vector2 Vector3"_L1},
    {"remove_at"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"remove_char"_L1, "String StringName"_L1}, {"remove_chars"_L1, "String StringName"_L1}, {"repeat"_L1, "String StringName"_L1},
    {"replace"_L1, "String StringName"_L1}, {"replace_char"_L1, "String StringName"_L1}, {"replace_chars"_L1, "String StringName"_L1},
    {"replacen"_L1, "String StringName"_L1},
    {"resize"_L1, "Array PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"reverse"_L1, "Array String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"rfind"_L1, "Array String StringName PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"rfind_custom"_L1, "Array"_L1}, {"rfindn"_L1, "String StringName"_L1}, {"right"_L1, "String StringName"_L1},
    {"rotated"_L1, "Vector2 Vector3 Basis Transform2D Transform3D"_L1}, {"rotated_local"_L1, "Transform2D Transform3D"_L1},
    {"round"_L1, "Vector2 Vector3 Vector4"_L1}, {"rpad"_L1, "String StringName"_L1}, {"rpc"_L1, "Callable"_L1}, {"rpc_id"_L1, "Callable"_L1},
    {"rsplit"_L1, "String StringName"_L1}, {"rstrip"_L1, "String StringName"_L1}, {"scaled"_L1, "Basis Transform2D Transform3D"_L1},
    {"scaled_local"_L1, "Basis Transform2D Transform3D"_L1},
    {"set"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"sha1_buffer"_L1, "String StringName"_L1}, {"sha1_text"_L1, "String StringName"_L1}, {"sha256_buffer"_L1, "String StringName"_L1},
    {"sha256_text"_L1, "String StringName"_L1}, {"shuffle"_L1, "Array"_L1}, {"sign"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1},
    {"signed_angle_to"_L1, "Vector3"_L1}, {"similarity"_L1, "String StringName"_L1}, {"simplify_path"_L1, "String StringName"_L1},
    {"size"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"slerp"_L1, "Vector2 Vector3 Quaternion Basis"_L1}, {"slerpni"_L1, "Quaternion"_L1},
    {"slice"_L1, "Array NodePath PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"slide"_L1, "Vector2 Vector3"_L1}, {"snapped"_L1, "Vector2 Vector2i Vector3 Vector3i Vector4 Vector4i"_L1},
    {"snappedf"_L1, "Vector2 Vector3 Vector4"_L1}, {"snappedi"_L1, "Vector2i Vector3i Vector4i"_L1},
    {"sort"_L1, "Array Dictionary PackedByteArray PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"sort_custom"_L1, "Array"_L1}, {"spherical_cubic_interpolate"_L1, "Quaternion"_L1}, {"spherical_cubic_interpolate_in_time"_L1, "Quaternion"_L1},
    {"split"_L1, "String StringName"_L1}, {"split_floats"_L1, "String StringName"_L1}, {"srgb_to_linear"_L1, "Color"_L1},
    {"strip_edges"_L1, "String StringName"_L1}, {"strip_escapes"_L1, "String StringName"_L1}, {"substr"_L1, "String StringName"_L1},
    {"tdotx"_L1, "Basis"_L1}, {"tdoty"_L1, "Basis"_L1}, {"tdotz"_L1, "Basis"_L1}, {"to_abgr32"_L1, "Color"_L1}, {"to_abgr64"_L1, "Color"_L1},
    {"to_argb32"_L1, "Color"_L1}, {"to_argb64"_L1, "Color"_L1}, {"to_ascii_buffer"_L1, "String StringName"_L1},
    {"to_byte_array"_L1, "PackedInt32Array PackedInt64Array PackedFloat32Array PackedFloat64Array PackedStringArray PackedVector2Array PackedVector3Array PackedVector4Array PackedColorArray"_L1},
    {"to_camel_case"_L1, "String StringName"_L1}, {"to_color_array"_L1, "PackedByteArray"_L1}, {"to_float"_L1, "String StringName"_L1},
    {"to_float32_array"_L1, "PackedByteArray"_L1}, {"to_float64_array"_L1, "PackedByteArray"_L1}, {"to_html"_L1, "Color"_L1},
    {"to_int"_L1, "String StringName"_L1}, {"to_int32_array"_L1, "PackedByteArray"_L1}, {"to_int64_array"_L1, "PackedByteArray"_L1},
    {"to_kebab_case"_L1, "String StringName"_L1}, {"to_lower"_L1, "String StringName"_L1}, {"to_multibyte_char_buffer"_L1, "String StringName"_L1},
    {"to_pascal_case"_L1, "String StringName"_L1}, {"to_rgba32"_L1, "Color"_L1}, {"to_rgba64"_L1, "Color"_L1},
    {"to_snake_case"_L1, "String StringName"_L1}, {"to_upper"_L1, "String StringName"_L1}, {"to_utf16_buffer"_L1, "String StringName"_L1},
    {"to_utf32_buffer"_L1, "String StringName"_L1}, {"to_utf8_buffer"_L1, "String StringName"_L1}, {"to_vector2_array"_L1, "PackedByteArray"_L1},
    {"to_vector3_array"_L1, "PackedByteArray"_L1}, {"to_vector4_array"_L1, "PackedByteArray"_L1}, {"to_wchar_buffer"_L1, "String StringName"_L1},
    {"translated"_L1, "Transform2D Transform3D"_L1}, {"translated_local"_L1, "Transform2D Transform3D"_L1}, {"transposed"_L1, "Basis"_L1},
    {"trim_prefix"_L1, "String StringName"_L1}, {"trim_suffix"_L1, "String StringName"_L1}, {"unbind"_L1, "Callable"_L1},
    {"unicode_at"_L1, "String StringName"_L1}, {"uri_decode"_L1, "String StringName"_L1}, {"uri_encode"_L1, "String StringName"_L1},
    {"uri_file_decode"_L1, "String StringName"_L1}, {"validate_filename"_L1, "String StringName"_L1},
    {"validate_node_name"_L1, "String StringName"_L1}, {"values"_L1, "Dictionary"_L1}, {"xml_escape"_L1, "String StringName"_L1},
    {"xml_unescape"_L1, "String StringName"_L1},
};

// ---- Python ----------------------------------------------------------

// dict's, list's, str's and set's methods, from Python 3.14's dir() (the
// __dunder__ names left out).
constexpr Shared PYTHON[] = {
    {"add"_L1, "set"_L1}, {"append"_L1, "list"_L1}, {"capitalize"_L1, "str"_L1}, {"casefold"_L1, "str"_L1}, {"center"_L1, "str"_L1},
    {"clear"_L1, "dict list set"_L1}, {"copy"_L1, "dict list set"_L1}, {"count"_L1, "list str"_L1}, {"difference"_L1, "set"_L1},
    {"difference_update"_L1, "set"_L1}, {"discard"_L1, "set"_L1}, {"encode"_L1, "str"_L1}, {"endswith"_L1, "str"_L1}, {"expandtabs"_L1, "str"_L1},
    {"extend"_L1, "list"_L1}, {"find"_L1, "str"_L1}, {"format"_L1, "str"_L1}, {"format_map"_L1, "str"_L1}, {"fromkeys"_L1, "dict"_L1},
    {"get"_L1, "dict"_L1}, {"index"_L1, "list str"_L1}, {"insert"_L1, "list"_L1}, {"intersection"_L1, "set"_L1},
    {"intersection_update"_L1, "set"_L1}, {"isalnum"_L1, "str"_L1}, {"isalpha"_L1, "str"_L1}, {"isascii"_L1, "str"_L1}, {"isdecimal"_L1, "str"_L1},
    {"isdigit"_L1, "str"_L1}, {"isdisjoint"_L1, "set"_L1}, {"isidentifier"_L1, "str"_L1}, {"islower"_L1, "str"_L1}, {"isnumeric"_L1, "str"_L1},
    {"isprintable"_L1, "str"_L1}, {"isspace"_L1, "str"_L1}, {"issubset"_L1, "set"_L1}, {"issuperset"_L1, "set"_L1}, {"istitle"_L1, "str"_L1},
    {"isupper"_L1, "str"_L1}, {"items"_L1, "dict"_L1}, {"join"_L1, "str"_L1}, {"keys"_L1, "dict"_L1}, {"ljust"_L1, "str"_L1}, {"lower"_L1, "str"_L1},
    {"lstrip"_L1, "str"_L1}, {"maketrans"_L1, "str"_L1}, {"partition"_L1, "str"_L1}, {"pop"_L1, "dict list set"_L1}, {"popitem"_L1, "dict"_L1},
    {"remove"_L1, "list set"_L1}, {"removeprefix"_L1, "str"_L1}, {"removesuffix"_L1, "str"_L1}, {"replace"_L1, "str"_L1}, {"reverse"_L1, "list"_L1},
    {"rfind"_L1, "str"_L1}, {"rindex"_L1, "str"_L1}, {"rjust"_L1, "str"_L1}, {"rpartition"_L1, "str"_L1}, {"rsplit"_L1, "str"_L1},
    {"rstrip"_L1, "str"_L1}, {"setdefault"_L1, "dict"_L1}, {"sort"_L1, "list"_L1}, {"split"_L1, "str"_L1}, {"splitlines"_L1, "str"_L1},
    {"startswith"_L1, "str"_L1}, {"strip"_L1, "str"_L1}, {"swapcase"_L1, "str"_L1}, {"symmetric_difference"_L1, "set"_L1},
    {"symmetric_difference_update"_L1, "set"_L1}, {"title"_L1, "str"_L1}, {"translate"_L1, "str"_L1}, {"union"_L1, "set"_L1},
    {"update"_L1, "dict set"_L1}, {"upper"_L1, "str"_L1}, {"values"_L1, "dict"_L1}, {"zfill"_L1, "str"_L1},
};

// ---- JavaScript and TypeScript ---------------------------------------

// Array's, Map's, Set's, String's and Promise's methods (and Map's and Set's
// `size`), from Node 26's prototypes.
constexpr Shared SCRIPT[] = {
    {"add"_L1, "Set"_L1}, {"at"_L1, "Array String"_L1}, {"catch"_L1, "Promise"_L1}, {"charAt"_L1, "String"_L1}, {"charCodeAt"_L1, "String"_L1},
    {"clear"_L1, "Map Set"_L1}, {"codePointAt"_L1, "String"_L1}, {"concat"_L1, "Array String"_L1}, {"copyWithin"_L1, "Array"_L1},
    {"delete"_L1, "Map Set"_L1}, {"difference"_L1, "Set"_L1}, {"endsWith"_L1, "String"_L1}, {"entries"_L1, "Array Map Set"_L1},
    {"every"_L1, "Array"_L1}, {"fill"_L1, "Array"_L1}, {"filter"_L1, "Array"_L1}, {"finally"_L1, "Promise"_L1}, {"find"_L1, "Array"_L1},
    {"findIndex"_L1, "Array"_L1}, {"findLast"_L1, "Array"_L1}, {"findLastIndex"_L1, "Array"_L1}, {"flat"_L1, "Array"_L1}, {"flatMap"_L1, "Array"_L1},
    {"forEach"_L1, "Array Map Set"_L1}, {"get"_L1, "Map"_L1}, {"getOrInsert"_L1, "Map"_L1}, {"getOrInsertComputed"_L1, "Map"_L1},
    {"has"_L1, "Map Set"_L1}, {"includes"_L1, "Array String"_L1}, {"indexOf"_L1, "Array String"_L1}, {"intersection"_L1, "Set"_L1},
    {"isDisjointFrom"_L1, "Set"_L1}, {"isSubsetOf"_L1, "Set"_L1}, {"isSupersetOf"_L1, "Set"_L1}, {"isWellFormed"_L1, "String"_L1},
    {"join"_L1, "Array"_L1}, {"keys"_L1, "Array Map Set"_L1}, {"lastIndexOf"_L1, "Array String"_L1}, {"localeCompare"_L1, "String"_L1},
    {"map"_L1, "Array"_L1}, {"match"_L1, "String"_L1}, {"matchAll"_L1, "String"_L1}, {"normalize"_L1, "String"_L1}, {"padEnd"_L1, "String"_L1},
    {"padStart"_L1, "String"_L1}, {"pop"_L1, "Array"_L1}, {"push"_L1, "Array"_L1}, {"reduce"_L1, "Array"_L1}, {"reduceRight"_L1, "Array"_L1},
    {"repeat"_L1, "String"_L1}, {"replace"_L1, "String"_L1}, {"replaceAll"_L1, "String"_L1}, {"reverse"_L1, "Array"_L1}, {"search"_L1, "String"_L1},
    {"set"_L1, "Map"_L1}, {"shift"_L1, "Array"_L1}, {"size"_L1, "Map Set"_L1}, {"slice"_L1, "Array String"_L1}, {"some"_L1, "Array"_L1},
    {"sort"_L1, "Array"_L1}, {"splice"_L1, "Array"_L1}, {"split"_L1, "String"_L1}, {"startsWith"_L1, "String"_L1}, {"substring"_L1, "String"_L1},
    {"symmetricDifference"_L1, "Set"_L1}, {"then"_L1, "Promise"_L1}, {"toLocaleLowerCase"_L1, "String"_L1}, {"toLocaleUpperCase"_L1, "String"_L1},
    {"toLowerCase"_L1, "String"_L1}, {"toReversed"_L1, "Array"_L1}, {"toSorted"_L1, "Array"_L1}, {"toSpliced"_L1, "Array"_L1},
    {"toUpperCase"_L1, "String"_L1}, {"toWellFormed"_L1, "String"_L1}, {"trim"_L1, "String"_L1}, {"trimEnd"_L1, "String"_L1},
    {"trimStart"_L1, "String"_L1}, {"union"_L1, "Set"_L1}, {"unshift"_L1, "Array"_L1}, {"values"_L1, "Array Map Set"_L1}, {"with"_L1, "Array"_L1},
};

// ---- C++ -------------------------------------------------------------

// The commonest methods of the standard library's containers and strings, and
// of Qt's, by hand (https://en.cppreference.com/w/cpp/container,
// https://doc.qt.io/qt-6/qstring.html, qlist.html, qhash.html, qmap.html).
constexpr Shared CPP_TYPES[] = {
    {"append"_L1, "std::string QString QList"_L1},
    {"at"_L1, "std::vector std::string std::map std::unordered_map QString QList"_L1},
    {"back"_L1, "std::vector std::string"_L1},
    {"begin"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"c_str"_L1, "std::string"_L1},
    {"clear"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"contains"_L1, "std::map std::unordered_map QString QList QHash QMap"_L1},
    {"count"_L1, "std::map std::unordered_map QString QList QHash QMap"_L1},
    {"data"_L1, "std::vector std::string QString QList"_L1},
    {"emplace"_L1, "std::vector std::map std::unordered_map QList"_L1},
    {"emplace_back"_L1, "std::vector QList"_L1},
    {"empty"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"end"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"ends_with"_L1, "std::string"_L1},
    {"endsWith"_L1, "QString"_L1},
    {"erase"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"find"_L1, "std::string std::map std::unordered_map QHash QMap"_L1},
    {"first"_L1, "QString QList"_L1},
    {"front"_L1, "std::vector std::string QString QList"_L1},
    {"indexOf"_L1, "QString QList"_L1},
    {"insert"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"isEmpty"_L1, "QString QList QHash QMap"_L1},
    {"keys"_L1, "QHash QMap"_L1},
    {"last"_L1, "QString QList"_L1},
    {"left"_L1, "QString"_L1},
    {"length"_L1, "std::string QString QList"_L1},
    {"mid"_L1, "QString QList"_L1},
    {"pop_back"_L1, "std::vector std::string QList"_L1},
    {"prepend"_L1, "QString QList"_L1},
    {"push_back"_L1, "std::vector std::string QString QList"_L1},
    {"remove"_L1, "QString QList QHash QMap"_L1},
    {"removeAt"_L1, "QList"_L1},
    {"replace"_L1, "std::string QString QList"_L1},
    {"reserve"_L1, "std::vector std::string std::unordered_map QString QList QHash"_L1},
    {"resize"_L1, "std::vector std::string QString QList"_L1},
    {"right"_L1, "QString"_L1},
    {"size"_L1, "std::vector std::string std::map std::unordered_map QString QList QHash QMap"_L1},
    {"split"_L1, "QString"_L1},
    {"starts_with"_L1, "std::string"_L1},
    {"startsWith"_L1, "QString"_L1},
    {"substr"_L1, "std::string"_L1},
    {"take"_L1, "QHash QMap"_L1},
    {"takeFirst"_L1, "QList"_L1},
    {"trimmed"_L1, "QString"_L1},
    {"value"_L1, "QList QHash QMap"_L1},
    {"values"_L1, "QHash QMap"_L1},
};

// ---- Kotlin and Java -------------------------------------------------

// The commonest methods of their collections and strings, by hand
// (https://kotlinlang.org/api/core/kotlin-stdlib/kotlin.collections/,
// https://docs.oracle.com/en/java/javase/21/docs/api/java.base/java/util/List.html,
// Map.html, String.html). Kotlin's `size` is a property; it is listed, since a
// project's own `size` meets the same calls.
constexpr Shared JVM[] = {
    {"add"_L1, "List Set"_L1},
    {"addAll"_L1, "List Set"_L1},
    {"clear"_L1, "List Map Set"_L1},
    {"contains"_L1, "List Set String"_L1},
    {"containsKey"_L1, "Map"_L1},
    {"endsWith"_L1, "String"_L1},
    {"filter"_L1, "Iterable"_L1},
    {"first"_L1, "Iterable"_L1},
    {"forEach"_L1, "Iterable Map"_L1},
    {"get"_L1, "List Map"_L1},
    {"getOrDefault"_L1, "Map"_L1},
    {"getOrPut"_L1, "Map"_L1},
    {"indexOf"_L1, "List String"_L1},
    {"isEmpty"_L1, "List Map Set String"_L1},
    {"joinToString"_L1, "Iterable"_L1},
    {"last"_L1, "Iterable"_L1},
    {"length"_L1, "String"_L1},
    {"map"_L1, "Iterable"_L1},
    {"put"_L1, "Map"_L1},
    {"remove"_L1, "List Map Set"_L1},
    {"replace"_L1, "String"_L1},
    {"size"_L1, "List Map Set"_L1},
    {"sorted"_L1, "Iterable"_L1},
    {"split"_L1, "String"_L1},
    {"startsWith"_L1, "String"_L1},
    {"substring"_L1, "String"_L1},
    {"trim"_L1, "String"_L1},
};

// ---- C# --------------------------------------------------------------

// The commonest methods of List, Dictionary, string and LINQ's Enumerable,
// by hand (https://learn.microsoft.com/dotnet/api/system.collections.generic.list-1,
// .dictionary-2, system.string, system.linq.enumerable).
constexpr Shared CSHARP[] = {
    {"Add"_L1, "List Dictionary"_L1},
    {"AddRange"_L1, "List"_L1},
    {"All"_L1, "Enumerable"_L1},
    {"Any"_L1, "Enumerable"_L1},
    {"Clear"_L1, "List Dictionary"_L1},
    {"Contains"_L1, "List string Enumerable"_L1},
    {"ContainsKey"_L1, "Dictionary"_L1},
    {"Count"_L1, "Enumerable"_L1},
    {"EndsWith"_L1, "string"_L1},
    {"Find"_L1, "List"_L1},
    {"FindAll"_L1, "List"_L1},
    {"First"_L1, "Enumerable"_L1},
    {"FirstOrDefault"_L1, "Enumerable"_L1},
    {"ForEach"_L1, "List"_L1},
    {"IndexOf"_L1, "List string"_L1},
    {"Insert"_L1, "List string"_L1},
    {"Max"_L1, "Enumerable"_L1},
    {"Min"_L1, "Enumerable"_L1},
    {"OrderBy"_L1, "Enumerable"_L1},
    {"Remove"_L1, "List Dictionary string"_L1},
    {"RemoveAt"_L1, "List"_L1},
    {"Replace"_L1, "string"_L1},
    {"Select"_L1, "Enumerable"_L1},
    {"Sort"_L1, "List"_L1},
    {"Split"_L1, "string"_L1},
    {"StartsWith"_L1, "string"_L1},
    {"Substring"_L1, "string"_L1},
    {"Sum"_L1, "Enumerable"_L1},
    {"ToArray"_L1, "List Enumerable"_L1},
    {"ToList"_L1, "Enumerable"_L1},
    {"ToLower"_L1, "string"_L1},
    {"ToUpper"_L1, "string"_L1},
    {"Trim"_L1, "string"_L1},
    {"TryGetValue"_L1, "Dictionary"_L1},
    {"Where"_L1, "Enumerable"_L1},
};

// "a", "a and b", "a, b and c", "a, b, c and d", or past four the first
// three "and N more".
QString sentence(const QStringList &items)
{
    if (items.size() <= 1) {
        return items.value(0);
    }
    if (items.size() > 4) {
        return items.mid(0, 3).join(u", "_s) + u" and %1 more"_s.arg(items.size() - 3);
    }
    return items.mid(0, items.size() - 1).join(u", "_s) + u" and "_s + items.last();
}

// What a file's extension says about its language's tables.
struct Language {
    const Shared *begin = nullptr;
    const Shared *end = nullptr;
    // Between a type and its method: "Array.size", "std::vector::size".
    QLatin1StringView between;
    // Godot's ten Packed…Array types, named once when several share a name.
    bool packed = false;
};

template<std::size_t N>
Language language(const Shared (&table)[N], QLatin1StringView between, bool packed = false)
{
    return {std::begin(table), std::end(table), between, packed};
}

Language languageOf(const QString &rel)
{
    // What follows the last '.' of the file's name.
    const QString file = rel.section(u'/', -1);
    const QString ext = file.contains(u'.') ? file.section(u'.', -1) : QString();
    if (ext == "gd"_L1) {
        return language(GODOT, "."_L1, true);
    }
    if (ext == "py"_L1) {
        return language(PYTHON, "."_L1);
    }
    for (QLatin1StringView script : {"js"_L1, "mjs"_L1, "cjs"_L1, "jsx"_L1, "ts"_L1, "mts"_L1, "cts"_L1, "tsx"_L1}) {
        if (ext == script) {
            return language(SCRIPT, "."_L1);
        }
    }
    for (QLatin1StringView cpp : {"cpp"_L1, "cc"_L1, "cxx"_L1, "c++"_L1, "h"_L1, "hh"_L1, "hpp"_L1, "hxx"_L1}) {
        if (ext == cpp) {
            return language(CPP_TYPES, "::"_L1);
        }
    }
    if (ext == "kt"_L1 || ext == "kts"_L1 || ext == "java"_L1) {
        return language(JVM, "."_L1);
    }
    if (ext == "cs"_L1) {
        return language(CSHARP, "."_L1);
    }
    return {};
}

}

QString sharedWith(const QString &rel, const QString &name)
{
    const Language lang = languageOf(rel);
    QLatin1StringView types;
    for (const Shared *row = lang.begin; row != lang.end; ++row) {
        if (name == row->method) {
            types = row->types;
            break;
        }
    }
    if (types.isEmpty()) {
        return {};
    }
    QStringList items;
    int packed = 0;
    for (QLatin1StringView type : QStringTokenizer(types, u' ')) {
        if (lang.packed && type.startsWith("Packed"_L1) && type.endsWith("Array"_L1)) {
            ++packed;
        }
        items.append(type + lang.between + name);
    }
    // Ten Packed arrays with a `size` would crowd out the rest of the
    // sentence: name them once, where the first of them stood (they are
    // last in Godot's order).
    if (packed > 1) {
        items.erase(items.end() - packed, items.end());
        items.append(u"the Packed arrays' "_s + name);
    }
    return sentence(items);
}

}
