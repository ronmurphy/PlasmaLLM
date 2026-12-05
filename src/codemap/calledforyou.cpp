// The names a language, framework or test runner calls for you (see
// calledforyou.h). Ported from Kognit's called_for_you.rs, list for list.
//
// Each list says which documentation it was read from. Only names that mean
// that thing are listed, and each list applies only where it can (a Django
// list only in a file that imports Django, Unity's only in a file that uses
// UnityEngine), so a project's own `update` or `get` elsewhere is still
// checked.
//
// Python's special methods (`__init__`), tests (`test_…`, `#[test]`, Go's
// `Test…`) and decorated code are not here: the map recognises them itself,
// by their shape. Godot's callbacks are (not in Kognit, which took every
// GDScript name starting with `_` for one, though `_` there also means
// private): the engine's own list, for the classes a script extends.

#include "calledforyou.h"

#include <QList>
#include <QStringTokenizer>
#include <QStringView>

#include <algorithm>
#include <iterator>

using namespace Qt::StringLiterals;

namespace CalledForYou
{

namespace
{

// Whether `name` is one of `list`'s.
template<std::size_t N>
bool listed(const QLatin1StringView (&list)[N], QStringView name)
{
    return std::any_of(std::begin(list), std::end(list), [name](QLatin1StringView item) {
        return name == item;
    });
}

// A line without the white space it starts with (Rust's trim_start).
QStringView trimStart(QStringView line)
{
    qsizetype at = 0;
    while (at < line.size() && line.at(at).isSpace()) {
        ++at;
    }
    return line.sliced(at);
}

// Whether any line of `text`, past its indent, starts with `first`, or with
// `second` when one is given.
bool anyLineStarts(const QString &text, QLatin1StringView first, QLatin1StringView second = {})
{
    for (QStringView line : QStringTokenizer(text, u'\n')) {
        const QStringView start = trimStart(line);
        if (start.startsWith(first) || (!second.isEmpty() && start.startsWith(second))) {
            return true;
        }
    }
    return false;
}

// ---- Python ----------------------------------------------------------

// unittest's set-up and tear-down, and its other names it calls.
// From https://docs.python.org/3/library/unittest.html (TestCase,
// IsolatedAsyncioTestCase, "Class and Module Fixtures", the load_tests
// protocol).
constexpr QLatin1StringView UNITTEST[] = {
    "setUp"_L1,
    "tearDown"_L1,
    "setUpClass"_L1,
    "tearDownClass"_L1,
    "setUpModule"_L1,
    "tearDownModule"_L1,
    "asyncSetUp"_L1,
    "asyncTearDown"_L1,
    "load_tests"_L1,
};

// pytest's xunit-style set-up and tear-down.
// From https://docs.pytest.org/en/stable/how-to/xunit_setup.html
constexpr QLatin1StringView PYTEST_XUNIT[] = {
    "setup_module"_L1,
    "teardown_module"_L1,
    "setup_class"_L1,
    "teardown_class"_L1,
    "setup_method"_L1,
    "teardown_method"_L1,
    "setup_function"_L1,
    "teardown_function"_L1,
};

// The methods Django's generic class-based views have for a subclass to
// override.
// From https://docs.djangoproject.com/en/stable/ref/class-based-views/flattened-index/
constexpr QLatin1StringView DJANGO_VIEWS[] = {
    "get"_L1,
    "post"_L1,
    "put"_L1,
    "patch"_L1,
    "delete"_L1,
    "options"_L1,
    "head"_L1,
    "dispatch"_L1,
    "setup"_L1,
    "http_method_not_allowed"_L1,
    "render_to_response"_L1,
    "get_context_data"_L1,
    "get_object"_L1,
    "get_queryset"_L1,
    "get_paginator"_L1,
    "paginate_queryset"_L1,
    "get_form"_L1,
    "get_form_class"_L1,
    "get_form_kwargs"_L1,
    "form_valid"_L1,
    "form_invalid"_L1,
    "get_success_url"_L1,
    "get_initial"_L1,
    "get_prefix"_L1,
    "get_redirect_url"_L1,
    "get_template_names"_L1,
    "get_context_object_name"_L1,
    "get_slug_field"_L1,
    "get_allow_empty"_L1,
    "get_ordering"_L1,
    "get_paginate_by"_L1,
    "get_paginate_orphans"_L1,
};

// Django's other names it calls on your classes:
// - a model's, from https://docs.djangoproject.com/en/stable/ref/models/instances/
// - a form's and a field's, from https://docs.djangoproject.com/en/stable/ref/forms/validation/
//   (with `clean_<field>`, matched by `clean_` in python())
// - a management command's, from https://docs.djangoproject.com/en/stable/howto/custom-management-commands/
// - an app's, from https://docs.djangoproject.com/en/stable/ref/applications/
// - a middleware's, from https://docs.djangoproject.com/en/stable/topics/http/middleware/
constexpr QLatin1StringView DJANGO_HOOKS[] = {
    // Models.
    "save"_L1,
    "clean"_L1,
    "clean_fields"_L1,
    "from_db"_L1,
    "refresh_from_db"_L1,
    "get_absolute_url"_L1,
    // Forms and fields.
    "to_python"_L1,
    "validate"_L1,
    // Management commands.
    "handle"_L1,
    "add_arguments"_L1,
    // Apps.
    "ready"_L1,
    // Middleware.
    "process_view"_L1,
    "process_exception"_L1,
    "process_template_response"_L1,
    "process_request"_L1,
    "process_response"_L1,
};

// Whether a Python file imports Django (`from django… import`, `import
// django`), so its classes are likely Django's views, models and forms.
bool importsDjango(const QString &text)
{
    return anyLineStarts(text, "from django"_L1, "import django"_L1);
}

QString python(const Spot &spot)
{
    const QStringView name = spot.name;
    const QString file = spot.rel.section(u'/', -1);
    // pytest collects `test_*.py` and `*_test.py`; `conftest.py` holds
    // fixtures and hooks for them.
    const bool testFile = file.startsWith("test_"_L1) || file.endsWith("_test.py"_L1) || file == "conftest.py"_L1;
    if (listed(UNITTEST, name) || (testFile && listed(PYTEST_XUNIT, name))) {
        return u"a test's set-up or tear-down, called by the test runner"_s;
    }
    // "pytest only searches for hook implementations whose names start
    // with `pytest_`" (https://docs.pytest.org/en/stable/how-to/writing_hook_functions.html).
    if (name.startsWith("pytest_"_L1)) {
        return u"a pytest hook, called by pytest"_s;
    }
    // "`test` prefixed test functions or methods inside `Test` prefixed
    // test classes" (https://docs.pytest.org/en/stable/explanation/goodpractices.html).
    if (spot.keyword == "class"_L1 && testFile && name.startsWith("Test"_L1)) {
        return u"a test class, collected by the test runner"_s;
    }
    if (importsDjango(spot.text)) {
        // A model's or a form's `class Meta`, read by Django.
        if (spot.keyword == "class"_L1 && spot.inClass && name == "Meta"_L1) {
            return u"Django's options for the class around it"_s;
        }
        // `clean_<field>` counts, but not a bare `clean_`.
        const QLatin1StringView clean = "clean_"_L1;
        const bool method = spot.inClass && spot.keyword != "class"_L1;
        if (method && (listed(DJANGO_VIEWS, name) || listed(DJANGO_HOOKS, name) || (name.startsWith(clean) && name.size() > clean.size()))) {
            return u"a Django hook, called by Django"_s;
        }
    }
    return {};
}

// ---- Go --------------------------------------------------------------

// Whether `name` is `prefix` then nothing, or then something that does not
// start with a lower-case letter: "Xxx does not start with a lowercase
// letter", so `Benchmarking` is not a benchmark, `BenchmarkSort` and
// `Benchmark_sort` are. (Rust reads the first code point, this the first
// UTF-16 unit: the same answer, since a-z are single units.)
bool goNamed(QStringView name, QLatin1StringView prefix)
{
    if (!name.startsWith(prefix)) {
        return false;
    }
    const QStringView rest = name.sliced(prefix.size());
    return rest.isEmpty() || !(rest.front() >= u'a' && rest.front() <= u'z');
}

// `go test` runs `BenchmarkXxx`, `FuzzXxx` and `Example…` functions in a
// `_test.go` file by their names (`Test…` the map recognises itself).
// From https://pkg.go.dev/testing
QString go(const Spot &spot)
{
    if (!spot.rel.endsWith("_test.go"_L1)) {
        return {};
    }
    // `Example`, `ExampleF`, `ExampleT_M`, with an optional suffix that
    // starts with `_` and a lower-case letter.
    if (goNamed(spot.name, "Benchmark"_L1) || goNamed(spot.name, "Fuzz"_L1) || goNamed(spot.name, "Example"_L1)) {
        return u"a benchmark, fuzz test or example, run by go test"_s;
    }
    return {};
}

// ---- Godot (GDScript) ------------------------------------------------

// Each of Godot's classes, the class it extends, and the virtual methods it
// declares (by spaces), which the engine calls on a script that extends it:
// from Godot 4.7.2's extension_api.json (`godot --dump-extension-api`), every
// class and every method marked is_virtual, by gen_tables.py (next to this
// file).
struct GodotClass {
    QLatin1StringView name;
    QLatin1StringView parent;
    QLatin1StringView virtuals;
};

constexpr GodotClass GODOT_CLASSES[] = {
    {"AESContext"_L1, "RefCounted"_L1, ""_L1}, {"AStar2D"_L1, "RefCounted"_L1, "_compute_cost _estimate_cost _filter_neighbor"_L1},
    {"AStar3D"_L1, "RefCounted"_L1, "_compute_cost _estimate_cost _filter_neighbor"_L1},
    {"AStarGrid2D"_L1, "RefCounted"_L1, "_compute_cost _estimate_cost"_L1}, {"AcceptDialog"_L1, "Window"_L1, ""_L1},
    {"AccessibilityServer"_L1, "Object"_L1, ""_L1}, {"AimModifier3D"_L1, "BoneConstraint3D"_L1, ""_L1},
    {"AnimatableBody2D"_L1, "StaticBody2D"_L1, ""_L1}, {"AnimatableBody3D"_L1, "StaticBody3D"_L1, ""_L1},
    {"AnimatedSprite2D"_L1, "Node2D"_L1, ""_L1}, {"AnimatedSprite3D"_L1, "SpriteBase3D"_L1, ""_L1}, {"AnimatedTexture"_L1, "Texture2D"_L1, ""_L1},
    {"Animation"_L1, "Resource"_L1, ""_L1}, {"AnimationLibrary"_L1, "Resource"_L1, ""_L1},
    {"AnimationMixer"_L1, "Node"_L1, "_post_process_key_value"_L1},
    {"AnimationNode"_L1, "Resource"_L1, "_get_caption _get_child_by_name _get_child_nodes _get_parameter_default_value _get_parameter_list _has_filter _is_parameter_read_only _process"_L1},
    {"AnimationNodeAdd2"_L1, "AnimationNodeSync"_L1, ""_L1}, {"AnimationNodeAdd3"_L1, "AnimationNodeSync"_L1, ""_L1},
    {"AnimationNodeAnimation"_L1, "AnimationRootNode"_L1, ""_L1}, {"AnimationNodeBlend2"_L1, "AnimationNodeSync"_L1, ""_L1},
    {"AnimationNodeBlend3"_L1, "AnimationNodeSync"_L1, ""_L1}, {"AnimationNodeBlendSpace1D"_L1, "AnimationRootNode"_L1, ""_L1},
    {"AnimationNodeBlendSpace2D"_L1, "AnimationRootNode"_L1, ""_L1}, {"AnimationNodeBlendTree"_L1, "AnimationRootNode"_L1, ""_L1},
    {"AnimationNodeExtension"_L1, "AnimationNode"_L1, "_process_animation_node"_L1}, {"AnimationNodeOneShot"_L1, "AnimationNodeSync"_L1, ""_L1},
    {"AnimationNodeOutput"_L1, "AnimationNode"_L1, ""_L1}, {"AnimationNodeStateMachine"_L1, "AnimationRootNode"_L1, ""_L1},
    {"AnimationNodeStateMachinePlayback"_L1, "Resource"_L1, ""_L1}, {"AnimationNodeStateMachineTransition"_L1, "Resource"_L1, ""_L1},
    {"AnimationNodeSub2"_L1, "AnimationNodeSync"_L1, ""_L1}, {"AnimationNodeSync"_L1, "AnimationNode"_L1, ""_L1},
    {"AnimationNodeTimeScale"_L1, "AnimationNode"_L1, ""_L1}, {"AnimationNodeTimeSeek"_L1, "AnimationNode"_L1, ""_L1},
    {"AnimationNodeTransition"_L1, "AnimationNodeSync"_L1, ""_L1}, {"AnimationPlayer"_L1, "AnimationMixer"_L1, ""_L1},
    {"AnimationRootNode"_L1, "AnimationNode"_L1, ""_L1}, {"AnimationTree"_L1, "AnimationMixer"_L1, ""_L1},
    {"Area2D"_L1, "CollisionObject2D"_L1, ""_L1}, {"Area3D"_L1, "CollisionObject3D"_L1, ""_L1}, {"AreaLight3D"_L1, "Light3D"_L1, ""_L1},
    {"ArrayMesh"_L1, "Mesh"_L1, ""_L1}, {"ArrayOccluder3D"_L1, "Occluder3D"_L1, ""_L1}, {"AspectRatioContainer"_L1, "Container"_L1, ""_L1},
    {"AtlasTexture"_L1, "Texture2D"_L1, ""_L1}, {"AudioBusLayout"_L1, "Resource"_L1, ""_L1}, {"AudioEffect"_L1, "Resource"_L1, "_instantiate"_L1},
    {"AudioEffectAmplify"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectBandLimitFilter"_L1, "AudioEffectFilter"_L1, ""_L1},
    {"AudioEffectBandPassFilter"_L1, "AudioEffectFilter"_L1, ""_L1}, {"AudioEffectCapture"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectChorus"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectCompressor"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectDelay"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectDistortion"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectEQ"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectEQ10"_L1, "AudioEffectEQ"_L1, ""_L1},
    {"AudioEffectEQ21"_L1, "AudioEffectEQ"_L1, ""_L1}, {"AudioEffectEQ6"_L1, "AudioEffectEQ"_L1, ""_L1},
    {"AudioEffectFilter"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectHardLimiter"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectHighPassFilter"_L1, "AudioEffectFilter"_L1, ""_L1}, {"AudioEffectHighShelfFilter"_L1, "AudioEffectFilter"_L1, ""_L1},
    {"AudioEffectInstance"_L1, "RefCounted"_L1, "_process _process_silence"_L1}, {"AudioEffectLimiter"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectLowPassFilter"_L1, "AudioEffectFilter"_L1, ""_L1}, {"AudioEffectLowShelfFilter"_L1, "AudioEffectFilter"_L1, ""_L1},
    {"AudioEffectNotchFilter"_L1, "AudioEffectFilter"_L1, ""_L1}, {"AudioEffectPanner"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectPhaser"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectPitchShift"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectRecord"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectReverb"_L1, "AudioEffect"_L1, ""_L1},
    {"AudioEffectSpectrumAnalyzer"_L1, "AudioEffect"_L1, ""_L1}, {"AudioEffectSpectrumAnalyzerInstance"_L1, "AudioEffectInstance"_L1, ""_L1},
    {"AudioEffectStereoEnhance"_L1, "AudioEffect"_L1, ""_L1}, {"AudioListener2D"_L1, "Node2D"_L1, ""_L1}, {"AudioListener3D"_L1, "Node3D"_L1, ""_L1},
    {"AudioSample"_L1, "RefCounted"_L1, ""_L1}, {"AudioSamplePlayback"_L1, "RefCounted"_L1, ""_L1}, {"AudioServer"_L1, "Object"_L1, ""_L1},
    {"AudioStream"_L1, "Resource"_L1, "_get_bar_beats _get_beat_count _get_bpm _get_length _get_parameter_list _get_stream_name _get_tags _has_loop _instantiate_playback _is_monophonic"_L1},
    {"AudioStreamGenerator"_L1, "AudioStream"_L1, ""_L1}, {"AudioStreamGeneratorPlayback"_L1, "AudioStreamPlaybackResampled"_L1, ""_L1},
    {"AudioStreamInteractive"_L1, "AudioStream"_L1, ""_L1}, {"AudioStreamMP3"_L1, "AudioStream"_L1, ""_L1},
    {"AudioStreamMicrophone"_L1, "AudioStream"_L1, ""_L1}, {"AudioStreamOggVorbis"_L1, "AudioStream"_L1, ""_L1},
    {"AudioStreamPlayback"_L1, "RefCounted"_L1, "_get_loop_count _get_parameter _get_playback_position _is_playing _mix _seek _set_parameter _start _stop _tag_used_streams"_L1},
    {"AudioStreamPlaybackInteractive"_L1, "AudioStreamPlayback"_L1, ""_L1},
    {"AudioStreamPlaybackOggVorbis"_L1, "AudioStreamPlaybackResampled"_L1, ""_L1},
    {"AudioStreamPlaybackPlaylist"_L1, "AudioStreamPlayback"_L1, ""_L1}, {"AudioStreamPlaybackPolyphonic"_L1, "AudioStreamPlayback"_L1, ""_L1},
    {"AudioStreamPlaybackResampled"_L1, "AudioStreamPlayback"_L1, "_get_stream_sampling_rate _mix_resampled"_L1},
    {"AudioStreamPlaybackSynchronized"_L1, "AudioStreamPlayback"_L1, ""_L1}, {"AudioStreamPlayer"_L1, "Node"_L1, ""_L1},
    {"AudioStreamPlayer2D"_L1, "Node2D"_L1, ""_L1}, {"AudioStreamPlayer3D"_L1, "Node3D"_L1, ""_L1},
    {"AudioStreamPlaylist"_L1, "AudioStream"_L1, ""_L1}, {"AudioStreamPolyphonic"_L1, "AudioStream"_L1, ""_L1},
    {"AudioStreamRandomizer"_L1, "AudioStream"_L1, ""_L1}, {"AudioStreamSynchronized"_L1, "AudioStream"_L1, ""_L1},
    {"AudioStreamWAV"_L1, "AudioStream"_L1, ""_L1}, {"AwaitTweener"_L1, "Tweener"_L1, ""_L1}, {"BackBufferCopy"_L1, "Node2D"_L1, ""_L1},
    {"BaseButton"_L1, "Control"_L1, "_pressed _toggled"_L1}, {"BaseMaterial3D"_L1, "Material"_L1, ""_L1}, {"BitMap"_L1, "Resource"_L1, ""_L1},
    {"BlitMaterial"_L1, "Material"_L1, ""_L1}, {"Bone2D"_L1, "Node2D"_L1, ""_L1}, {"BoneAttachment3D"_L1, "Node3D"_L1, ""_L1},
    {"BoneConstraint3D"_L1, "SkeletonModifier3D"_L1, ""_L1}, {"BoneMap"_L1, "Resource"_L1, ""_L1},
    {"BoneTwistDisperser3D"_L1, "SkeletonModifier3D"_L1, ""_L1}, {"BoxContainer"_L1, "Container"_L1, ""_L1},
    {"BoxMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"BoxOccluder3D"_L1, "Occluder3D"_L1, ""_L1}, {"BoxShape3D"_L1, "Shape3D"_L1, ""_L1},
    {"Button"_L1, "BaseButton"_L1, ""_L1}, {"ButtonGroup"_L1, "Resource"_L1, ""_L1}, {"CCDIK3D"_L1, "IterateIK3D"_L1, ""_L1},
    {"CPUParticles2D"_L1, "Node2D"_L1, ""_L1}, {"CPUParticles3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"CSGBox3D"_L1, "CSGPrimitive3D"_L1, ""_L1},
    {"CSGCombiner3D"_L1, "CSGShape3D"_L1, ""_L1}, {"CSGCylinder3D"_L1, "CSGPrimitive3D"_L1, ""_L1}, {"CSGMesh3D"_L1, "CSGPrimitive3D"_L1, ""_L1},
    {"CSGPolygon3D"_L1, "CSGPrimitive3D"_L1, ""_L1}, {"CSGPrimitive3D"_L1, "CSGShape3D"_L1, ""_L1},
    {"CSGShape3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"CSGSphere3D"_L1, "CSGPrimitive3D"_L1, ""_L1}, {"CSGTorus3D"_L1, "CSGPrimitive3D"_L1, ""_L1},
    {"CallbackTweener"_L1, "Tweener"_L1, ""_L1}, {"Camera2D"_L1, "Node2D"_L1, ""_L1}, {"Camera3D"_L1, "Node3D"_L1, ""_L1},
    {"CameraAttributes"_L1, "Resource"_L1, ""_L1}, {"CameraAttributesPhysical"_L1, "CameraAttributes"_L1, ""_L1},
    {"CameraAttributesPractical"_L1, "CameraAttributes"_L1, ""_L1},
    {"CameraFeed"_L1, "RefCounted"_L1, "_activate_feed _deactivate_feed _get_formats _set_format"_L1}, {"CameraServer"_L1, "Object"_L1, ""_L1},
    {"CameraTexture"_L1, "Texture2D"_L1, ""_L1}, {"CanvasGroup"_L1, "Node2D"_L1, ""_L1}, {"CanvasItem"_L1, "Node"_L1, "_draw"_L1},
    {"CanvasItemMaterial"_L1, "Material"_L1, ""_L1}, {"CanvasLayer"_L1, "Node"_L1, ""_L1}, {"CanvasModulate"_L1, "Node2D"_L1, ""_L1},
    {"CanvasTexture"_L1, "Texture2D"_L1, ""_L1}, {"CapsuleMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"CapsuleShape2D"_L1, "Shape2D"_L1, ""_L1},
    {"CapsuleShape3D"_L1, "Shape3D"_L1, ""_L1}, {"CenterContainer"_L1, "Container"_L1, ""_L1}, {"ChainIK3D"_L1, "IKModifier3D"_L1, ""_L1},
    {"CharFXTransform"_L1, "RefCounted"_L1, ""_L1}, {"CharacterBody2D"_L1, "PhysicsBody2D"_L1, ""_L1},
    {"CharacterBody3D"_L1, "PhysicsBody3D"_L1, ""_L1}, {"CheckBox"_L1, "Button"_L1, ""_L1}, {"CheckButton"_L1, "Button"_L1, ""_L1},
    {"CircleShape2D"_L1, "Shape2D"_L1, ""_L1}, {"ClassDB"_L1, "Object"_L1, ""_L1},
    {"CodeEdit"_L1, "TextEdit"_L1, "_confirm_code_completion _filter_code_completion_candidates _request_code_completion"_L1},
    {"CodeHighlighter"_L1, "SyntaxHighlighter"_L1, ""_L1},
    {"CollisionObject2D"_L1, "Node2D"_L1, "_input_event _mouse_enter _mouse_exit _mouse_shape_enter _mouse_shape_exit"_L1},
    {"CollisionObject3D"_L1, "Node3D"_L1, "_input_event _mouse_enter _mouse_exit"_L1}, {"CollisionPolygon2D"_L1, "Node2D"_L1, ""_L1},
    {"CollisionPolygon3D"_L1, "Node3D"_L1, ""_L1}, {"CollisionShape2D"_L1, "Node2D"_L1, ""_L1}, {"CollisionShape3D"_L1, "Node3D"_L1, ""_L1},
    {"ColorPalette"_L1, "Resource"_L1, ""_L1}, {"ColorPicker"_L1, "VBoxContainer"_L1, ""_L1}, {"ColorPickerButton"_L1, "Button"_L1, ""_L1},
    {"ColorRect"_L1, "Control"_L1, ""_L1}, {"Compositor"_L1, "Resource"_L1, ""_L1}, {"CompositorEffect"_L1, "Resource"_L1, "_render_callback"_L1},
    {"CompressedCubemap"_L1, "CompressedTextureLayered"_L1, ""_L1}, {"CompressedCubemapArray"_L1, "CompressedTextureLayered"_L1, ""_L1},
    {"CompressedTexture2D"_L1, "Texture2D"_L1, ""_L1}, {"CompressedTexture2DArray"_L1, "CompressedTextureLayered"_L1, ""_L1},
    {"CompressedTexture3D"_L1, "Texture3D"_L1, ""_L1}, {"CompressedTextureLayered"_L1, "TextureLayered"_L1, ""_L1},
    {"ConcavePolygonShape2D"_L1, "Shape2D"_L1, ""_L1}, {"ConcavePolygonShape3D"_L1, "Shape3D"_L1, ""_L1},
    {"ConeTwistJoint3D"_L1, "Joint3D"_L1, ""_L1}, {"ConfigFile"_L1, "RefCounted"_L1, ""_L1}, {"ConfirmationDialog"_L1, "AcceptDialog"_L1, ""_L1},
    {"Container"_L1, "Control"_L1, "_get_allowed_size_flags_horizontal _get_allowed_size_flags_vertical"_L1},
    {"Control"_L1, "CanvasItem"_L1, "_accessibility_get_contextual_info _can_drop_data _drop_data _get_accessibility_container_name _get_cursor_shape _get_drag_data _get_maximum_size _get_minimum_size _get_tooltip _get_tooltip_auto_translate_mode_at _gui_input _has_point _make_custom_tooltip _structured_text_parser"_L1},
    {"ConvertTransformModifier3D"_L1, "BoneConstraint3D"_L1, ""_L1}, {"ConvexPolygonShape2D"_L1, "Shape2D"_L1, ""_L1},
    {"ConvexPolygonShape3D"_L1, "Shape3D"_L1, ""_L1}, {"CopyTransformModifier3D"_L1, "BoneConstraint3D"_L1, ""_L1},
    {"Crypto"_L1, "RefCounted"_L1, ""_L1}, {"CryptoKey"_L1, "Resource"_L1, ""_L1}, {"Cubemap"_L1, "ImageTextureLayered"_L1, ""_L1},
    {"CubemapArray"_L1, "ImageTextureLayered"_L1, ""_L1}, {"Curve"_L1, "Resource"_L1, ""_L1}, {"Curve2D"_L1, "Resource"_L1, ""_L1},
    {"Curve3D"_L1, "Resource"_L1, ""_L1}, {"CurveTexture"_L1, "Texture2D"_L1, ""_L1}, {"CurveXYZTexture"_L1, "Texture2D"_L1, ""_L1},
    {"CylinderMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"CylinderShape3D"_L1, "Shape3D"_L1, ""_L1}, {"DPITexture"_L1, "Texture2D"_L1, ""_L1},
    {"DTLSServer"_L1, "RefCounted"_L1, ""_L1}, {"DampedSpringJoint2D"_L1, "Joint2D"_L1, ""_L1}, {"Decal"_L1, "VisualInstance3D"_L1, ""_L1},
    {"DirAccess"_L1, "RefCounted"_L1, ""_L1}, {"DirectionalLight2D"_L1, "Light2D"_L1, ""_L1}, {"DirectionalLight3D"_L1, "Light3D"_L1, ""_L1},
    {"DisplayServer"_L1, "Object"_L1, ""_L1}, {"DrawableTexture2D"_L1, "Texture2D"_L1, ""_L1}, {"ENetConnection"_L1, "RefCounted"_L1, ""_L1},
    {"ENetMultiplayerPeer"_L1, "MultiplayerPeer"_L1, ""_L1}, {"ENetPacketPeer"_L1, "PacketPeer"_L1, ""_L1},
    {"EditorCommandPalette"_L1, "ConfirmationDialog"_L1, ""_L1}, {"EditorContextMenuPlugin"_L1, "RefCounted"_L1, "_popup_menu"_L1},
    {"EditorDebuggerPlugin"_L1, "RefCounted"_L1, "_breakpoint_set_in_tree _breakpoints_cleared_in_tree _capture _goto_script_line _has_capture _setup_session"_L1},
    {"EditorDebuggerSession"_L1, "RefCounted"_L1, ""_L1},
    {"EditorDock"_L1, "MarginContainer"_L1, "_load_layout_from_config _save_layout_to_config _update_layout"_L1},
    {"EditorExportPlatform"_L1, "RefCounted"_L1, ""_L1}, {"EditorExportPlatformAndroid"_L1, "EditorExportPlatform"_L1, ""_L1},
    {"EditorExportPlatformAppleEmbedded"_L1, "EditorExportPlatform"_L1, ""_L1},
    {"EditorExportPlatformExtension"_L1, "EditorExportPlatform"_L1, "_can_export _cleanup _export_pack _export_pack_patch _export_project _export_zip _export_zip_patch _get_binary_extensions _get_debug_protocol _get_device_architecture _get_export_option_visibility _get_export_option_warning _get_export_options _get_logo _get_name _get_option_icon _get_option_label _get_option_tooltip _get_options_count _get_options_tooltip _get_os_name _get_platform_features _get_preset_features _get_run_icon _has_valid_export_configuration _has_valid_project_configuration _initialize _is_executable _poll_export _run _should_update_export_options"_L1},
    {"EditorExportPlatformIOS"_L1, "EditorExportPlatformAppleEmbedded"_L1, ""_L1},
    {"EditorExportPlatformLinuxBSD"_L1, "EditorExportPlatformPC"_L1, ""_L1}, {"EditorExportPlatformMacOS"_L1, "EditorExportPlatform"_L1, ""_L1},
    {"EditorExportPlatformPC"_L1, "EditorExportPlatform"_L1, ""_L1},
    {"EditorExportPlatformVisionOS"_L1, "EditorExportPlatformAppleEmbedded"_L1, ""_L1},
    {"EditorExportPlatformWeb"_L1, "EditorExportPlatform"_L1, ""_L1}, {"EditorExportPlatformWindows"_L1, "EditorExportPlatformPC"_L1, ""_L1},
    {"EditorExportPlugin"_L1, "RefCounted"_L1, "_begin_customize_resources _begin_customize_scenes _customize_resource _customize_scene _end_customize_resources _end_customize_scenes _end_generate_apple_embedded_project _export_begin _export_end _export_file _get_android_dependencies _get_android_dependencies_maven_repos _get_android_libraries _get_android_manifest_activity_element_contents _get_android_manifest_application_element_contents _get_android_manifest_element_contents _get_customization_configuration_hash _get_export_features _get_export_option_visibility _get_export_option_warning _get_export_options _get_export_options_overrides _get_name _should_update_export_options _supports_platform _update_android_prebuilt_manifest"_L1},
    {"EditorExportPreset"_L1, "RefCounted"_L1, ""_L1}, {"EditorFeatureProfile"_L1, "RefCounted"_L1, ""_L1},
    {"EditorFileDialog"_L1, "FileDialog"_L1, ""_L1}, {"EditorFileSystem"_L1, "Node"_L1, ""_L1}, {"EditorFileSystemDirectory"_L1, "Object"_L1, ""_L1},
    {"EditorFileSystemImportFormatSupportQuery"_L1, "RefCounted"_L1, "_get_file_extensions _is_active _query"_L1},
    {"EditorImportPlugin"_L1, "ResourceImporter"_L1, "_can_import_threaded _get_format_version _get_import_options _get_import_order _get_importer_name _get_option_visibility _get_preset_count _get_preset_name _get_priority _get_recognized_extensions _get_resource_type _get_save_extension _get_visible_name _import"_L1},
    {"EditorInspector"_L1, "ScrollContainer"_L1, ""_L1},
    {"EditorInspectorPlugin"_L1, "RefCounted"_L1, "_can_handle _parse_begin _parse_category _parse_end _parse_group _parse_property"_L1},
    {"EditorInterface"_L1, "Object"_L1, ""_L1},
    {"EditorNode3DGizmo"_L1, "Node3DGizmo"_L1, "_begin_handle_action _commit_handle _commit_subgizmos _get_handle_name _get_handle_value _get_subgizmo_transform _is_handle_highlighted _redraw _set_handle _set_subgizmo_transform _subgizmos_intersect_frustum _subgizmos_intersect_ray"_L1},
    {"EditorNode3DGizmoPlugin"_L1, "Resource"_L1, "_begin_handle_action _can_be_hidden _can_commit_handle_on_click _commit_handle _commit_subgizmos _create_gizmo _get_gizmo_name _get_handle_name _get_handle_value _get_priority _get_subgizmo_transform _has_gizmo _is_handle_highlighted _is_selectable_when_hidden _redraw _set_handle _set_subgizmo_transform _subgizmos_intersect_frustum _subgizmos_intersect_ray"_L1},
    {"EditorPaths"_L1, "Object"_L1, ""_L1},
    {"EditorPlugin"_L1, "Node"_L1, "_apply_changes _build _clear _disable_plugin _edit _enable_plugin _forward_3d_draw_over_viewport _forward_3d_force_draw_over_viewport _forward_3d_gui_input _forward_canvas_draw_over_viewport _forward_canvas_force_draw_over_viewport _forward_canvas_gui_input _get_breakpoints _get_plugin_icon _get_plugin_name _get_state _get_unsaved_status _get_window_layout _handles _has_main_screen _make_visible _run_scene _save_external_data _set_state _set_window_layout"_L1},
    {"EditorProperty"_L1, "Container"_L1, "_set_read_only _update_property"_L1},
    {"EditorResourceConversionPlugin"_L1, "RefCounted"_L1, "_convert _converts_to _handles"_L1},
    {"EditorResourcePicker"_L1, "HBoxContainer"_L1, "_handle_menu_selected _set_create_options"_L1}, {"EditorResourcePreview"_L1, "Node"_L1, ""_L1},
    {"EditorResourcePreviewGenerator"_L1, "RefCounted"_L1, "_can_generate_small_preview _generate _generate_from_path _generate_small_preview_automatically _handles"_L1},
    {"EditorResourceTooltipPlugin"_L1, "RefCounted"_L1, "_handles _make_tooltip_for_path"_L1},
    {"EditorSceneFormatImporter"_L1, "RefCounted"_L1, "_get_extensions _get_import_options _get_option_visibility _import_scene"_L1},
    {"EditorSceneFormatImporterBlend"_L1, "EditorSceneFormatImporter"_L1, ""_L1},
    {"EditorSceneFormatImporterFBX2GLTF"_L1, "EditorSceneFormatImporter"_L1, ""_L1},
    {"EditorSceneFormatImporterGLTF"_L1, "EditorSceneFormatImporter"_L1, ""_L1},
    {"EditorSceneFormatImporterUFBX"_L1, "EditorSceneFormatImporter"_L1, ""_L1}, {"EditorScenePostImport"_L1, "RefCounted"_L1, "_post_import"_L1},
    {"EditorScenePostImportPlugin"_L1, "RefCounted"_L1, "_get_import_options _get_internal_import_options _get_internal_option_update_view_required _get_internal_option_visibility _get_option_visibility _internal_process _post_process _pre_process"_L1},
    {"EditorScript"_L1, "RefCounted"_L1, "_run"_L1}, {"EditorScriptPicker"_L1, "EditorResourcePicker"_L1, ""_L1},
    {"EditorSelection"_L1, "Object"_L1, ""_L1}, {"EditorSettings"_L1, "Resource"_L1, ""_L1}, {"EditorSpinSlider"_L1, "Range"_L1, ""_L1},
    {"EditorSyntaxHighlighter"_L1, "SyntaxHighlighter"_L1, "_create _get_name _get_supported_languages"_L1},
    {"EditorToaster"_L1, "HBoxContainer"_L1, ""_L1},
    {"EditorTranslationParserPlugin"_L1, "RefCounted"_L1, "_customize_strings _get_recognized_extensions _parse_file"_L1},
    {"EditorUndoRedoManager"_L1, "Object"_L1, ""_L1},
    {"EditorVCSInterface"_L1, "Object"_L1, "_allow_amends _checkout_branch _commit _create_branch _create_remote _discard_file _fetch _get_branch_list _get_current_branch_name _get_diff _get_line_diff _get_modified_files_data _get_previous_commits _get_remotes _get_vcs_name _initialize _pull _push _remove_branch _remove_remote _set_credentials _shut_down _stage_file _unstage_file"_L1},
    {"EncodedObjectAsID"_L1, "RefCounted"_L1, ""_L1}, {"Engine"_L1, "Object"_L1, ""_L1}, {"EngineDebugger"_L1, "Object"_L1, ""_L1},
    {"EngineProfiler"_L1, "RefCounted"_L1, "_add_frame _tick _toggle"_L1}, {"Environment"_L1, "Resource"_L1, ""_L1},
    {"Expression"_L1, "RefCounted"_L1, ""_L1}, {"ExternalTexture"_L1, "Texture2D"_L1, ""_L1}, {"FABRIK3D"_L1, "IterateIK3D"_L1, ""_L1},
    {"FBXDocument"_L1, "GLTFDocument"_L1, ""_L1}, {"FBXState"_L1, "GLTFState"_L1, ""_L1}, {"FastNoiseLite"_L1, "Noise"_L1, ""_L1},
    {"FileAccess"_L1, "RefCounted"_L1, ""_L1}, {"FileDialog"_L1, "ConfirmationDialog"_L1, ""_L1}, {"FileSystemDock"_L1, "EditorDock"_L1, ""_L1},
    {"FlowContainer"_L1, "Container"_L1, ""_L1}, {"FogMaterial"_L1, "Material"_L1, ""_L1}, {"FogVolume"_L1, "VisualInstance3D"_L1, ""_L1},
    {"FoldableContainer"_L1, "Container"_L1, ""_L1}, {"FoldableGroup"_L1, "Resource"_L1, ""_L1}, {"Font"_L1, "Resource"_L1, ""_L1},
    {"FontFile"_L1, "Font"_L1, ""_L1}, {"FontVariation"_L1, "Font"_L1, ""_L1}, {"FramebufferCacheRD"_L1, "Object"_L1, ""_L1},
    {"GDExtension"_L1, "Resource"_L1, ""_L1}, {"GDExtensionManager"_L1, "Object"_L1, ""_L1}, {"GDScript"_L1, "Script"_L1, ""_L1},
    {"GDScriptLanguageProtocol"_L1, "JSONRPC"_L1, ""_L1}, {"GDScriptSyntaxHighlighter"_L1, "EditorSyntaxHighlighter"_L1, ""_L1},
    {"GDScriptTextDocument"_L1, "RefCounted"_L1, ""_L1}, {"GDScriptWorkspace"_L1, "RefCounted"_L1, ""_L1}, {"GLTFAccessor"_L1, "Resource"_L1, ""_L1},
    {"GLTFAnimation"_L1, "Resource"_L1, ""_L1}, {"GLTFBufferView"_L1, "Resource"_L1, ""_L1}, {"GLTFCamera"_L1, "Resource"_L1, ""_L1},
    {"GLTFDocument"_L1, "Resource"_L1, ""_L1},
    {"GLTFDocumentExtension"_L1, "Resource"_L1, "_convert_scene_node _export_get_property_list _export_node _export_object_model_property _export_post _export_post_convert _export_preflight _export_preserialize _generate_scene_node _get_image_file_extension _get_saveable_image_formats _get_supported_extensions _import_node _import_object_model_property _import_post _import_post_parse _import_pre_generate _import_preflight _parse_image_data _parse_node_extensions _parse_texture_json _save_image_at_path _serialize_image_to_bytes _serialize_texture_json"_L1},
    {"GLTFDocumentExtensionConvertImporterMesh"_L1, "GLTFDocumentExtension"_L1, ""_L1}, {"GLTFLight"_L1, "Resource"_L1, ""_L1},
    {"GLTFMesh"_L1, "Resource"_L1, ""_L1}, {"GLTFNode"_L1, "Resource"_L1, ""_L1}, {"GLTFObjectModelProperty"_L1, "RefCounted"_L1, ""_L1},
    {"GLTFPhysicsBody"_L1, "Resource"_L1, ""_L1}, {"GLTFPhysicsShape"_L1, "Resource"_L1, ""_L1}, {"GLTFSkeleton"_L1, "Resource"_L1, ""_L1},
    {"GLTFSkin"_L1, "Resource"_L1, ""_L1}, {"GLTFSpecGloss"_L1, "Resource"_L1, ""_L1}, {"GLTFState"_L1, "Resource"_L1, ""_L1},
    {"GLTFTexture"_L1, "Resource"_L1, ""_L1}, {"GLTFTextureSampler"_L1, "Resource"_L1, ""_L1}, {"GPUParticles2D"_L1, "Node2D"_L1, ""_L1},
    {"GPUParticles3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"GPUParticlesAttractor3D"_L1, "VisualInstance3D"_L1, ""_L1},
    {"GPUParticlesAttractorBox3D"_L1, "GPUParticlesAttractor3D"_L1, ""_L1},
    {"GPUParticlesAttractorSphere3D"_L1, "GPUParticlesAttractor3D"_L1, ""_L1},
    {"GPUParticlesAttractorVectorField3D"_L1, "GPUParticlesAttractor3D"_L1, ""_L1}, {"GPUParticlesCollision3D"_L1, "VisualInstance3D"_L1, ""_L1},
    {"GPUParticlesCollisionBox3D"_L1, "GPUParticlesCollision3D"_L1, ""_L1},
    {"GPUParticlesCollisionHeightField3D"_L1, "GPUParticlesCollision3D"_L1, ""_L1},
    {"GPUParticlesCollisionSDF3D"_L1, "GPUParticlesCollision3D"_L1, ""_L1},
    {"GPUParticlesCollisionSphere3D"_L1, "GPUParticlesCollision3D"_L1, ""_L1}, {"Generic6DOFJoint3D"_L1, "Joint3D"_L1, ""_L1},
    {"Geometry2D"_L1, "Object"_L1, ""_L1}, {"Geometry3D"_L1, "Object"_L1, ""_L1}, {"GeometryInstance3D"_L1, "VisualInstance3D"_L1, ""_L1},
    {"GodotInstance"_L1, "Object"_L1, ""_L1}, {"Gradient"_L1, "Resource"_L1, ""_L1}, {"GradientTexture1D"_L1, "Texture2D"_L1, ""_L1},
    {"GradientTexture2D"_L1, "Texture2D"_L1, ""_L1},
    {"GraphEdit"_L1, "Control"_L1, "_get_connection_line _is_in_input_hotzone _is_in_output_hotzone _is_node_hover_valid"_L1},
    {"GraphElement"_L1, "Container"_L1, ""_L1}, {"GraphFrame"_L1, "GraphElement"_L1, ""_L1}, {"GraphNode"_L1, "GraphElement"_L1, "_draw_port"_L1},
    {"GridContainer"_L1, "Container"_L1, ""_L1}, {"GridMap"_L1, "Node3D"_L1, ""_L1}, {"GridMapEditorPlugin"_L1, "EditorPlugin"_L1, ""_L1},
    {"GrooveJoint2D"_L1, "Joint2D"_L1, ""_L1}, {"HBoxContainer"_L1, "BoxContainer"_L1, ""_L1}, {"HFlowContainer"_L1, "FlowContainer"_L1, ""_L1},
    {"HMACContext"_L1, "RefCounted"_L1, ""_L1}, {"HScrollBar"_L1, "ScrollBar"_L1, ""_L1}, {"HSeparator"_L1, "Separator"_L1, ""_L1},
    {"HSlider"_L1, "Slider"_L1, ""_L1}, {"HSplitContainer"_L1, "SplitContainer"_L1, ""_L1}, {"HTTPClient"_L1, "RefCounted"_L1, ""_L1},
    {"HTTPRequest"_L1, "Node"_L1, ""_L1}, {"HashingContext"_L1, "RefCounted"_L1, ""_L1}, {"HeightMapShape3D"_L1, "Shape3D"_L1, ""_L1},
    {"HingeJoint3D"_L1, "Joint3D"_L1, ""_L1}, {"IKModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1}, {"IP"_L1, "Object"_L1, ""_L1},
    {"Image"_L1, "Resource"_L1, ""_L1}, {"ImageFormatLoader"_L1, "RefCounted"_L1, ""_L1},
    {"ImageFormatLoaderExtension"_L1, "ImageFormatLoader"_L1, "_get_recognized_extensions _load_image"_L1},
    {"ImageTexture"_L1, "Texture2D"_L1, ""_L1}, {"ImageTexture3D"_L1, "Texture3D"_L1, ""_L1}, {"ImageTextureLayered"_L1, "TextureLayered"_L1, ""_L1},
    {"ImmediateMesh"_L1, "Mesh"_L1, ""_L1}, {"ImporterMesh"_L1, "Resource"_L1, ""_L1}, {"ImporterMeshInstance3D"_L1, "Node3D"_L1, ""_L1},
    {"Input"_L1, "Object"_L1, ""_L1}, {"InputEvent"_L1, "Resource"_L1, ""_L1}, {"InputEventAction"_L1, "InputEvent"_L1, ""_L1},
    {"InputEventFromWindow"_L1, "InputEvent"_L1, ""_L1}, {"InputEventGesture"_L1, "InputEventWithModifiers"_L1, ""_L1},
    {"InputEventJoypadButton"_L1, "InputEvent"_L1, ""_L1}, {"InputEventJoypadMotion"_L1, "InputEvent"_L1, ""_L1},
    {"InputEventKey"_L1, "InputEventWithModifiers"_L1, ""_L1}, {"InputEventMIDI"_L1, "InputEvent"_L1, ""_L1},
    {"InputEventMagnifyGesture"_L1, "InputEventGesture"_L1, ""_L1}, {"InputEventMouse"_L1, "InputEventWithModifiers"_L1, ""_L1},
    {"InputEventMouseButton"_L1, "InputEventMouse"_L1, ""_L1}, {"InputEventMouseMotion"_L1, "InputEventMouse"_L1, ""_L1},
    {"InputEventPanGesture"_L1, "InputEventGesture"_L1, ""_L1}, {"InputEventScreenDrag"_L1, "InputEventFromWindow"_L1, ""_L1},
    {"InputEventScreenTouch"_L1, "InputEventFromWindow"_L1, ""_L1}, {"InputEventShortcut"_L1, "InputEvent"_L1, ""_L1},
    {"InputEventWithModifiers"_L1, "InputEventFromWindow"_L1, ""_L1}, {"InputMap"_L1, "Object"_L1, ""_L1},
    {"InstancePlaceholder"_L1, "Node"_L1, ""_L1}, {"IntervalTweener"_L1, "Tweener"_L1, ""_L1}, {"ItemList"_L1, "Control"_L1, ""_L1},
    {"IterateIK3D"_L1, "ChainIK3D"_L1, ""_L1}, {"JNISingleton"_L1, "Object"_L1, ""_L1}, {"JSON"_L1, "Resource"_L1, ""_L1},
    {"JSONRPC"_L1, "Object"_L1, ""_L1}, {"JacobianIK3D"_L1, "IterateIK3D"_L1, ""_L1}, {"JavaClass"_L1, "RefCounted"_L1, ""_L1},
    {"JavaClassWrapper"_L1, "Object"_L1, ""_L1}, {"JavaObject"_L1, "RefCounted"_L1, ""_L1}, {"JavaScriptBridge"_L1, "Object"_L1, ""_L1},
    {"JavaScriptObject"_L1, "RefCounted"_L1, ""_L1}, {"Joint2D"_L1, "Node2D"_L1, ""_L1}, {"Joint3D"_L1, "Node3D"_L1, ""_L1},
    {"JointLimitation3D"_L1, "Resource"_L1, ""_L1}, {"JointLimitationCone3D"_L1, "JointLimitation3D"_L1, ""_L1},
    {"KinematicCollision2D"_L1, "RefCounted"_L1, ""_L1}, {"KinematicCollision3D"_L1, "RefCounted"_L1, ""_L1}, {"Label"_L1, "Control"_L1, ""_L1},
    {"Label3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"LabelSettings"_L1, "Resource"_L1, ""_L1}, {"Light2D"_L1, "Node2D"_L1, ""_L1},
    {"Light3D"_L1, "VisualInstance3D"_L1, ""_L1}, {"LightOccluder2D"_L1, "Node2D"_L1, ""_L1}, {"LightmapGI"_L1, "VisualInstance3D"_L1, ""_L1},
    {"LightmapGIData"_L1, "Resource"_L1, ""_L1}, {"LightmapProbe"_L1, "Node3D"_L1, ""_L1}, {"Lightmapper"_L1, "RefCounted"_L1, ""_L1},
    {"LightmapperRD"_L1, "Lightmapper"_L1, ""_L1}, {"LimitAngularVelocityModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"Line2D"_L1, "Node2D"_L1, ""_L1}, {"LineEdit"_L1, "Control"_L1, ""_L1}, {"LinkButton"_L1, "BaseButton"_L1, ""_L1},
    {"Logger"_L1, "RefCounted"_L1, "_log_error _log_message"_L1}, {"LookAtModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"MainLoop"_L1, "Object"_L1, "_finalize _initialize _physics_process _process"_L1}, {"MarginContainer"_L1, "Container"_L1, ""_L1},
    {"Marker2D"_L1, "Node2D"_L1, ""_L1}, {"Marker3D"_L1, "Node3D"_L1, ""_L1}, {"Marshalls"_L1, "Object"_L1, ""_L1},
    {"Material"_L1, "Resource"_L1, "_can_do_next_pass _can_use_render_priority _get_shader_mode _get_shader_rid"_L1},
    {"MenuBar"_L1, "Control"_L1, ""_L1}, {"MenuButton"_L1, "Button"_L1, ""_L1},
    {"Mesh"_L1, "Resource"_L1, "_get_aabb _get_blend_shape_count _get_blend_shape_name _get_surface_count _set_blend_shape_name _surface_get_array_index_len _surface_get_array_len _surface_get_arrays _surface_get_blend_shape_arrays _surface_get_format _surface_get_lods _surface_get_material _surface_get_primitive_type _surface_set_material"_L1},
    {"MeshConvexDecompositionSettings"_L1, "RefCounted"_L1, ""_L1}, {"MeshDataTool"_L1, "RefCounted"_L1, ""_L1},
    {"MeshInstance2D"_L1, "Node2D"_L1, ""_L1}, {"MeshInstance3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"MeshLibrary"_L1, "Resource"_L1, ""_L1},
    {"MeshTexture"_L1, "Texture2D"_L1, ""_L1}, {"MethodTweener"_L1, "Tweener"_L1, ""_L1}, {"MissingNode"_L1, "Node"_L1, ""_L1},
    {"MissingResource"_L1, "Resource"_L1, ""_L1}, {"MobileVRInterface"_L1, "XRInterface"_L1, ""_L1},
    {"ModifierBoneTarget3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"MovieWriter"_L1, "Object"_L1, "_get_audio_mix_rate _get_audio_speaker_mode _get_supported_extensions _handles_file _write_begin _write_end _write_frame"_L1},
    {"MultiMesh"_L1, "Resource"_L1, ""_L1}, {"MultiMeshInstance2D"_L1, "Node2D"_L1, ""_L1},
    {"MultiMeshInstance3D"_L1, "GeometryInstance3D"_L1, ""_L1}, {"MultiplayerAPI"_L1, "RefCounted"_L1, ""_L1},
    {"MultiplayerAPIExtension"_L1, "MultiplayerAPI"_L1, "_get_multiplayer_peer _get_peer_ids _get_remote_sender_id _get_unique_id _object_configuration_add _object_configuration_remove _poll _rpc _set_multiplayer_peer"_L1},
    {"MultiplayerPeer"_L1, "PacketPeer"_L1, ""_L1},
    {"MultiplayerPeerExtension"_L1, "MultiplayerPeer"_L1, "_close _disconnect_peer _get_available_packet_count _get_connection_status _get_max_packet_size _get_packet _get_packet_channel _get_packet_mode _get_packet_peer _get_packet_script _get_transfer_channel _get_transfer_mode _get_unique_id _is_refusing_new_connections _is_server _is_server_relay_supported _poll _put_packet _put_packet_script _set_refuse_new_connections _set_target_peer _set_transfer_channel _set_transfer_mode"_L1},
    {"MultiplayerSpawner"_L1, "Node"_L1, ""_L1}, {"MultiplayerSynchronizer"_L1, "Node"_L1, ""_L1}, {"Mutex"_L1, "RefCounted"_L1, ""_L1},
    {"NativeMenu"_L1, "Object"_L1, ""_L1}, {"NavigationAgent2D"_L1, "Node"_L1, ""_L1}, {"NavigationAgent3D"_L1, "Node"_L1, ""_L1},
    {"NavigationLink2D"_L1, "Node2D"_L1, ""_L1}, {"NavigationLink3D"_L1, "Node3D"_L1, ""_L1}, {"NavigationMesh"_L1, "Resource"_L1, ""_L1},
    {"NavigationMeshGenerator"_L1, "Object"_L1, ""_L1}, {"NavigationMeshSourceGeometryData2D"_L1, "Resource"_L1, ""_L1},
    {"NavigationMeshSourceGeometryData3D"_L1, "Resource"_L1, ""_L1}, {"NavigationObstacle2D"_L1, "Node2D"_L1, ""_L1},
    {"NavigationObstacle3D"_L1, "Node3D"_L1, ""_L1}, {"NavigationPathQueryParameters2D"_L1, "RefCounted"_L1, ""_L1},
    {"NavigationPathQueryParameters3D"_L1, "RefCounted"_L1, ""_L1}, {"NavigationPathQueryResult2D"_L1, "RefCounted"_L1, ""_L1},
    {"NavigationPathQueryResult3D"_L1, "RefCounted"_L1, ""_L1}, {"NavigationPolygon"_L1, "Resource"_L1, ""_L1},
    {"NavigationRegion2D"_L1, "Node2D"_L1, ""_L1}, {"NavigationRegion3D"_L1, "Node3D"_L1, ""_L1}, {"NavigationServer2D"_L1, "Object"_L1, ""_L1},
    {"NavigationServer2DManager"_L1, "Object"_L1, ""_L1}, {"NavigationServer3D"_L1, "Object"_L1, ""_L1},
    {"NavigationServer3DManager"_L1, "Object"_L1, ""_L1}, {"NinePatchRect"_L1, "Control"_L1, ""_L1},
    {"Node"_L1, "Object"_L1, "_enter_tree _exit_tree _get_accessibility_configuration_warnings _get_configuration_warnings _get_focused_accessibility_element _input _physics_process _process _ready _shortcut_input _unhandled_input _unhandled_key_input"_L1},
    {"Node2D"_L1, "CanvasItem"_L1, ""_L1}, {"Node3D"_L1, "Node"_L1, ""_L1}, {"Node3DGizmo"_L1, "RefCounted"_L1, ""_L1},
    {"Noise"_L1, "Resource"_L1, ""_L1}, {"NoiseTexture2D"_L1, "Texture2D"_L1, ""_L1}, {"NoiseTexture3D"_L1, "Texture3D"_L1, ""_L1},
    {"ORMMaterial3D"_L1, "BaseMaterial3D"_L1, ""_L1}, {"OS"_L1, "Object"_L1, ""_L1}, {"Object"_L1, ""_L1, ""_L1},
    {"Occluder3D"_L1, "Resource"_L1, ""_L1}, {"OccluderInstance3D"_L1, "VisualInstance3D"_L1, ""_L1}, {"OccluderPolygon2D"_L1, "Resource"_L1, ""_L1},
    {"OfflineMultiplayerPeer"_L1, "MultiplayerPeer"_L1, ""_L1}, {"OggPacketSequence"_L1, "Resource"_L1, ""_L1},
    {"OggPacketSequencePlayback"_L1, "RefCounted"_L1, ""_L1}, {"OmniLight3D"_L1, "Light3D"_L1, ""_L1},
    {"OpenXRAPIExtension"_L1, "RefCounted"_L1, ""_L1}, {"OpenXRAction"_L1, "Resource"_L1, ""_L1},
    {"OpenXRActionBindingModifier"_L1, "OpenXRBindingModifier"_L1, ""_L1}, {"OpenXRActionMap"_L1, "Resource"_L1, ""_L1},
    {"OpenXRActionSet"_L1, "Resource"_L1, ""_L1}, {"OpenXRAnalogThresholdModifier"_L1, "OpenXRActionBindingModifier"_L1, ""_L1},
    {"OpenXRAnchorTracker"_L1, "OpenXRSpatialEntityTracker"_L1, ""_L1},
    {"OpenXRAndroidThreadSettingsExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRBindingModifier"_L1, "Resource"_L1, "_get_description _get_ip_modification"_L1},
    {"OpenXRBindingModifierEditor"_L1, "PanelContainer"_L1, ""_L1}, {"OpenXRCompositionLayer"_L1, "Node3D"_L1, ""_L1},
    {"OpenXRCompositionLayerCylinder"_L1, "OpenXRCompositionLayer"_L1, ""_L1},
    {"OpenXRCompositionLayerEquirect"_L1, "OpenXRCompositionLayer"_L1, ""_L1}, {"OpenXRCompositionLayerQuad"_L1, "OpenXRCompositionLayer"_L1, ""_L1},
    {"OpenXRDpadBindingModifier"_L1, "OpenXRIPBindingModifier"_L1, ""_L1},
    {"OpenXRExtensionWrapper"_L1, "Object"_L1, "_get_composition_layer _get_composition_layer_count _get_composition_layer_order _get_requested_extensions _get_suggested_tracker_names _get_viewport_composition_layer_extension_properties _get_viewport_composition_layer_extension_property_defaults _on_before_instance_created _on_event_polled _on_instance_created _on_instance_destroyed _on_main_swapchains_created _on_post_draw_viewport _on_pre_draw_viewport _on_pre_render _on_process _on_register_metadata _on_session_created _on_session_destroyed _on_state_exiting _on_state_focused _on_state_idle _on_state_loss_pending _on_state_ready _on_state_stopping _on_state_synchronized _on_state_visible _on_sync_actions _on_viewport_composition_layer_destroyed _prepare_view_configuration _print_view_configuration_info _set_android_surface_swapchain_create_info_and_get_next_pointer _set_frame_end_info_and_get_next_pointer _set_frame_wait_info_and_get_next_pointer _set_hand_joint_locations_and_get_next_pointer _set_instance_create_info_and_get_next_pointer _set_projection_layer_and_get_next_pointer _set_projection_views_and_get_next_pointer _set_reference_space_create_info_and_get_next_pointer _set_session_create_and_get_next_pointer _set_swapchain_create_info_and_get_next_pointer _set_system_properties_and_get_next_pointer _set_view_configuration_and_get_next_pointer _set_view_locate_info_and_get_next_pointer _set_viewport_composition_layer_and_get_next_pointer"_L1},
    {"OpenXRExtensionWrapperExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRFrameSynthesisExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1}, {"OpenXRFutureExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRFutureResult"_L1, "RefCounted"_L1, ""_L1}, {"OpenXRHand"_L1, "Node3D"_L1, ""_L1}, {"OpenXRHapticBase"_L1, "Resource"_L1, ""_L1},
    {"OpenXRHapticVibration"_L1, "OpenXRHapticBase"_L1, ""_L1}, {"OpenXRIPBinding"_L1, "Resource"_L1, ""_L1},
    {"OpenXRIPBindingModifier"_L1, "OpenXRBindingModifier"_L1, ""_L1}, {"OpenXRInteractionProfile"_L1, "Resource"_L1, ""_L1},
    {"OpenXRInteractionProfileEditor"_L1, "OpenXRInteractionProfileEditorBase"_L1, ""_L1},
    {"OpenXRInteractionProfileEditorBase"_L1, "HBoxContainer"_L1, ""_L1}, {"OpenXRInteractionProfileMetadata"_L1, "Object"_L1, ""_L1},
    {"OpenXRInterface"_L1, "XRInterface"_L1, ""_L1}, {"OpenXRMarkerTracker"_L1, "OpenXRSpatialEntityTracker"_L1, ""_L1},
    {"OpenXRPlaneTracker"_L1, "OpenXRSpatialEntityTracker"_L1, ""_L1}, {"OpenXRRenderModel"_L1, "Node3D"_L1, ""_L1},
    {"OpenXRRenderModelExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1}, {"OpenXRRenderModelManager"_L1, "Node3D"_L1, ""_L1},
    {"OpenXRSpatialAnchorCapability"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationAnchor"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationAprilTag"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationAruco"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, "RefCounted"_L1, "_get_configuration _has_valid_configuration"_L1},
    {"OpenXRSpatialCapabilityConfigurationMicroQrCode"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationPlaneTracking"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialCapabilityConfigurationQrCode"_L1, "OpenXRSpatialCapabilityConfigurationBaseHeader"_L1, ""_L1},
    {"OpenXRSpatialComponentAnchorList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentBounded2DList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentBounded3DList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentData"_L1, "RefCounted"_L1, "_get_component_type _get_structure_data _set_capacity"_L1},
    {"OpenXRSpatialComponentMarkerList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentMesh2DList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentMesh3DList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentParentList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentPersistenceList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentPlaneAlignmentList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentPlaneSemanticLabelList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialComponentPolygon2DList"_L1, "OpenXRSpatialComponentData"_L1, ""_L1},
    {"OpenXRSpatialContextPersistenceConfig"_L1, "OpenXRStructureBase"_L1, ""_L1},
    {"OpenXRSpatialEntityExtension"_L1, "OpenXRExtensionWrapper"_L1, ""_L1}, {"OpenXRSpatialEntityTracker"_L1, "XRPositionalTracker"_L1, ""_L1},
    {"OpenXRSpatialMarkerTrackingCapability"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRSpatialPlaneTrackingCapability"_L1, "OpenXRExtensionWrapper"_L1, ""_L1},
    {"OpenXRSpatialQueryResultData"_L1, "OpenXRSpatialComponentData"_L1, ""_L1}, {"OpenXRStructureBase"_L1, "RefCounted"_L1, "_get_header"_L1},
    {"OpenXRVisibilityMask"_L1, "VisualInstance3D"_L1, ""_L1}, {"OptimizedTranslation"_L1, "Translation"_L1, ""_L1},
    {"OptionButton"_L1, "Button"_L1, ""_L1}, {"PCKPacker"_L1, "RefCounted"_L1, ""_L1}, {"PackedDataContainer"_L1, "Resource"_L1, ""_L1},
    {"PackedDataContainerRef"_L1, "RefCounted"_L1, ""_L1}, {"PackedScene"_L1, "Resource"_L1, ""_L1}, {"PacketPeer"_L1, "RefCounted"_L1, ""_L1},
    {"PacketPeerDTLS"_L1, "PacketPeer"_L1, ""_L1},
    {"PacketPeerExtension"_L1, "PacketPeer"_L1, "_get_available_packet_count _get_max_packet_size _get_packet _put_packet"_L1},
    {"PacketPeerStream"_L1, "PacketPeer"_L1, ""_L1}, {"PacketPeerUDP"_L1, "PacketPeer"_L1, ""_L1}, {"Panel"_L1, "Control"_L1, ""_L1},
    {"PanelContainer"_L1, "Container"_L1, ""_L1}, {"PanoramaSkyMaterial"_L1, "Material"_L1, ""_L1}, {"Parallax2D"_L1, "Node2D"_L1, ""_L1},
    {"ParallaxBackground"_L1, "CanvasLayer"_L1, ""_L1}, {"ParallaxLayer"_L1, "Node2D"_L1, ""_L1},
    {"ParticleProcessMaterial"_L1, "Material"_L1, ""_L1}, {"Path2D"_L1, "Node2D"_L1, ""_L1}, {"Path3D"_L1, "Node3D"_L1, ""_L1},
    {"PathFollow2D"_L1, "Node2D"_L1, ""_L1}, {"PathFollow3D"_L1, "Node3D"_L1, ""_L1}, {"Performance"_L1, "Object"_L1, ""_L1},
    {"PhysicalBone2D"_L1, "RigidBody2D"_L1, ""_L1}, {"PhysicalBone3D"_L1, "PhysicsBody3D"_L1, "_integrate_forces"_L1},
    {"PhysicalBoneSimulator3D"_L1, "SkeletonModifier3D"_L1, ""_L1}, {"PhysicalSkyMaterial"_L1, "Material"_L1, ""_L1},
    {"PhysicsBody2D"_L1, "CollisionObject2D"_L1, ""_L1}, {"PhysicsBody3D"_L1, "CollisionObject3D"_L1, ""_L1},
    {"PhysicsDirectBodyState2D"_L1, "Object"_L1, ""_L1},
    {"PhysicsDirectBodyState2DExtension"_L1, "PhysicsDirectBodyState2D"_L1, "_add_constant_central_force _add_constant_force _add_constant_torque _apply_central_force _apply_central_impulse _apply_force _apply_impulse _apply_torque _apply_torque_impulse _get_angular_velocity _get_center_of_mass _get_center_of_mass_local _get_collision_layer _get_collision_mask _get_constant_force _get_constant_torque _get_contact_collider _get_contact_collider_id _get_contact_collider_object _get_contact_collider_position _get_contact_collider_shape _get_contact_collider_velocity_at_position _get_contact_count _get_contact_impulse _get_contact_local_normal _get_contact_local_position _get_contact_local_shape _get_contact_local_velocity_at_position _get_inverse_inertia _get_inverse_mass _get_linear_velocity _get_space_state _get_step _get_total_angular_damp _get_total_gravity _get_total_linear_damp _get_transform _get_velocity_at_local_position _integrate_forces _is_sleeping _set_angular_velocity _set_collision_layer _set_collision_mask _set_constant_force _set_constant_torque _set_linear_velocity _set_sleep_state _set_transform"_L1},
    {"PhysicsDirectBodyState3D"_L1, "Object"_L1, ""_L1},
    {"PhysicsDirectBodyState3DExtension"_L1, "PhysicsDirectBodyState3D"_L1, "_add_constant_central_force _add_constant_force _add_constant_torque _apply_central_force _apply_central_impulse _apply_force _apply_impulse _apply_torque _apply_torque_impulse _get_angular_velocity _get_center_of_mass _get_center_of_mass_local _get_collision_layer _get_collision_mask _get_constant_force _get_constant_torque _get_contact_collider _get_contact_collider_id _get_contact_collider_object _get_contact_collider_position _get_contact_collider_shape _get_contact_collider_velocity_at_position _get_contact_count _get_contact_impulse _get_contact_local_normal _get_contact_local_position _get_contact_local_shape _get_contact_local_velocity_at_position _get_inverse_inertia _get_inverse_inertia_tensor _get_inverse_mass _get_linear_velocity _get_principal_inertia_axes _get_space_state _get_step _get_total_angular_damp _get_total_gravity _get_total_linear_damp _get_transform _get_velocity_at_local_position _integrate_forces _is_sleeping _set_angular_velocity _set_collision_layer _set_collision_mask _set_constant_force _set_constant_torque _set_linear_velocity _set_sleep_state _set_transform"_L1},
    {"PhysicsDirectSpaceState2D"_L1, "Object"_L1, ""_L1},
    {"PhysicsDirectSpaceState2DExtension"_L1, "PhysicsDirectSpaceState2D"_L1, "_cast_motion _collide_shape _intersect_point _intersect_ray _intersect_shape _rest_info"_L1},
    {"PhysicsDirectSpaceState3D"_L1, "Object"_L1, ""_L1},
    {"PhysicsDirectSpaceState3DExtension"_L1, "PhysicsDirectSpaceState3D"_L1, "_cast_motion _collide_shape _get_closest_point_to_object_volume _intersect_point _intersect_ray _intersect_shape _rest_info"_L1},
    {"PhysicsMaterial"_L1, "Resource"_L1, ""_L1}, {"PhysicsPointQueryParameters2D"_L1, "RefCounted"_L1, ""_L1},
    {"PhysicsPointQueryParameters3D"_L1, "RefCounted"_L1, ""_L1}, {"PhysicsRayQueryParameters2D"_L1, "RefCounted"_L1, ""_L1},
    {"PhysicsRayQueryParameters3D"_L1, "RefCounted"_L1, ""_L1}, {"PhysicsServer2D"_L1, "Object"_L1, ""_L1},
    {"PhysicsServer2DExtension"_L1, "PhysicsServer2D"_L1, "_area_add_shape _area_attach_canvas_instance_id _area_attach_object_instance_id _area_clear_shapes _area_create _area_get_canvas_instance_id _area_get_collision_layer _area_get_collision_mask _area_get_object_instance_id _area_get_param _area_get_shape _area_get_shape_count _area_get_shape_transform _area_get_space _area_get_transform _area_remove_shape _area_set_area_monitor_callback _area_set_collision_layer _area_set_collision_mask _area_set_monitor_callback _area_set_monitorable _area_set_param _area_set_pickable _area_set_shape _area_set_shape_disabled _area_set_shape_transform _area_set_space _area_set_transform _body_add_collision_exception _body_add_constant_central_force _body_add_constant_force _body_add_constant_torque _body_add_shape _body_apply_central_force _body_apply_central_impulse _body_apply_force _body_apply_impulse _body_apply_torque _body_apply_torque_impulse _body_attach_canvas_instance_id _body_attach_object_instance_id _body_clear_shapes _body_collide_shape _body_create _body_get_canvas_instance_id _body_get_collision_exceptions _body_get_collision_layer _body_get_collision_mask _body_get_collision_priority _body_get_constant_force _body_get_constant_torque _body_get_contacts_reported_depth_threshold _body_get_continuous_collision_detection_mode _body_get_direct_state _body_get_max_contacts_reported _body_get_mode _body_get_object_instance_id _body_get_param _body_get_shape _body_get_shape_count _body_get_shape_transform _body_get_space _body_get_state _body_is_omitting_force_integration _body_remove_collision_exception _body_remove_shape _body_reset_mass_properties _body_set_axis_velocity _body_set_collision_layer _body_set_collision_mask _body_set_collision_priority _body_set_constant_force _body_set_constant_torque _body_set_contacts_reported_depth_threshold _body_set_continuous_collision_detection_mode _body_set_force_integration_callback _body_set_max_contacts_reported _body_set_mode _body_set_omit_force_integration _body_set_param _body_set_pickable _body_set_shape _body_set_shape_as_one_way_collision _body_set_shape_disabled _body_set_shape_transform _body_set_space _body_set_state _body_set_state_sync_callback _body_test_motion _capsule_shape_create _circle_shape_create _concave_polygon_shape_create _convex_polygon_shape_create _damped_spring_joint_get_param _damped_spring_joint_set_param _end_sync _finish _flush_queries _free_rid _get_process_info _init _is_flushing_queries _joint_clear _joint_create _joint_disable_collisions_between_bodies _joint_get_param _joint_get_type _joint_is_disabled_collisions_between_bodies _joint_make_damped_spring _joint_make_groove _joint_make_pin _joint_set_param _pin_joint_get_flag _pin_joint_get_param _pin_joint_set_flag _pin_joint_set_param _rectangle_shape_create _segment_shape_create _separation_ray_shape_create _set_active _shape_collide _shape_get_custom_solver_bias _shape_get_data _shape_get_type _shape_set_custom_solver_bias _shape_set_data _space_create _space_get_contact_count _space_get_contacts _space_get_direct_state _space_get_param _space_is_active _space_set_active _space_set_debug_contacts _space_set_param _step _sync _world_boundary_shape_create"_L1},
    {"PhysicsServer2DManager"_L1, "Object"_L1, ""_L1}, {"PhysicsServer3D"_L1, "Object"_L1, ""_L1},
    {"PhysicsServer3DExtension"_L1, "PhysicsServer3D"_L1, "_area_add_shape _area_attach_object_instance_id _area_clear_shapes _area_create _area_get_collision_layer _area_get_collision_mask _area_get_object_instance_id _area_get_param _area_get_shape _area_get_shape_count _area_get_shape_transform _area_get_space _area_get_transform _area_remove_shape _area_set_area_monitor_callback _area_set_collision_layer _area_set_collision_mask _area_set_monitor_callback _area_set_monitorable _area_set_param _area_set_ray_pickable _area_set_shape _area_set_shape_disabled _area_set_shape_transform _area_set_space _area_set_transform _body_add_collision_exception _body_add_constant_central_force _body_add_constant_force _body_add_constant_torque _body_add_shape _body_apply_central_force _body_apply_central_impulse _body_apply_force _body_apply_impulse _body_apply_torque _body_apply_torque_impulse _body_attach_object_instance_id _body_clear_shapes _body_create _body_get_collision_exceptions _body_get_collision_layer _body_get_collision_mask _body_get_collision_priority _body_get_constant_force _body_get_constant_torque _body_get_contacts_reported_depth_threshold _body_get_direct_state _body_get_max_contacts_reported _body_get_mode _body_get_object_instance_id _body_get_param _body_get_shape _body_get_shape_count _body_get_shape_transform _body_get_space _body_get_state _body_get_user_flags _body_is_axis_locked _body_is_continuous_collision_detection_enabled _body_is_omitting_force_integration _body_remove_collision_exception _body_remove_shape _body_reset_mass_properties _body_set_axis_lock _body_set_axis_velocity _body_set_collision_layer _body_set_collision_mask _body_set_collision_priority _body_set_constant_force _body_set_constant_torque _body_set_contacts_reported_depth_threshold _body_set_enable_continuous_collision_detection _body_set_force_integration_callback _body_set_max_contacts_reported _body_set_mode _body_set_omit_force_integration _body_set_param _body_set_ray_pickable _body_set_shape _body_set_shape_disabled _body_set_shape_transform _body_set_space _body_set_state _body_set_state_sync_callback _body_set_user_flags _body_test_motion _box_shape_create _capsule_shape_create _concave_polygon_shape_create _cone_twist_joint_get_param _cone_twist_joint_set_param _convex_polygon_shape_create _custom_shape_create _cylinder_shape_create _end_sync _finish _flush_queries _free_rid _generic_6dof_joint_get_flag _generic_6dof_joint_get_param _generic_6dof_joint_set_flag _generic_6dof_joint_set_param _get_process_info _heightmap_shape_create _hinge_joint_get_flag _hinge_joint_get_param _hinge_joint_set_flag _hinge_joint_set_param _init _is_flushing_queries _joint_clear _joint_create _joint_disable_collisions_between_bodies _joint_get_solver_priority _joint_get_type _joint_is_disabled_collisions_between_bodies _joint_make_cone_twist _joint_make_generic_6dof _joint_make_hinge _joint_make_hinge_simple _joint_make_pin _joint_make_slider _joint_set_solver_priority _pin_joint_get_local_a _pin_joint_get_local_b _pin_joint_get_param _pin_joint_set_local_a _pin_joint_set_local_b _pin_joint_set_param _separation_ray_shape_create _set_active _shape_get_custom_solver_bias _shape_get_data _shape_get_margin _shape_get_type _shape_set_custom_solver_bias _shape_set_data _shape_set_margin _slider_joint_get_param _slider_joint_set_param _soft_body_add_collision_exception _soft_body_apply_central_force _soft_body_apply_central_impulse _soft_body_apply_point_force _soft_body_apply_point_impulse _soft_body_create _soft_body_get_bounds _soft_body_get_collision_exceptions _soft_body_get_collision_layer _soft_body_get_collision_mask _soft_body_get_damping_coefficient _soft_body_get_drag_coefficient _soft_body_get_linear_stiffness _soft_body_get_point_global_position _soft_body_get_pressure_coefficient _soft_body_get_shrinking_factor _soft_body_get_simulation_precision _soft_body_get_space _soft_body_get_state _soft_body_get_total_mass _soft_body_is_point_pinned _soft_body_move_point _soft_body_pin_point _soft_body_remove_all_pinned_points _soft_body_remove_collision_exception _soft_body_set_collision_layer _soft_body_set_collision_mask _soft_body_set_damping_coefficient _soft_body_set_drag_coefficient _soft_body_set_linear_stiffness _soft_body_set_mesh _soft_body_set_pressure_coefficient _soft_body_set_ray_pickable _soft_body_set_shrinking_factor _soft_body_set_simulation_precision _soft_body_set_space _soft_body_set_state _soft_body_set_total_mass _soft_body_set_transform _soft_body_update_rendering_server _space_create _space_get_contact_count _space_get_contacts _space_get_direct_state _space_get_param _space_is_active _space_set_active _space_set_debug_contacts _space_set_param _sphere_shape_create _step _sync _world_boundary_shape_create"_L1},
    {"PhysicsServer3DManager"_L1, "Object"_L1, ""_L1},
    {"PhysicsServer3DRenderingServerHandler"_L1, "Object"_L1, "_set_aabb _set_normal _set_vertex"_L1},
    {"PhysicsShapeQueryParameters2D"_L1, "RefCounted"_L1, ""_L1}, {"PhysicsShapeQueryParameters3D"_L1, "RefCounted"_L1, ""_L1},
    {"PhysicsTestMotionParameters2D"_L1, "RefCounted"_L1, ""_L1}, {"PhysicsTestMotionParameters3D"_L1, "RefCounted"_L1, ""_L1},
    {"PhysicsTestMotionResult2D"_L1, "RefCounted"_L1, ""_L1}, {"PhysicsTestMotionResult3D"_L1, "RefCounted"_L1, ""_L1},
    {"PinJoint2D"_L1, "Joint2D"_L1, ""_L1}, {"PinJoint3D"_L1, "Joint3D"_L1, ""_L1}, {"PlaceholderCubemap"_L1, "PlaceholderTextureLayered"_L1, ""_L1},
    {"PlaceholderCubemapArray"_L1, "PlaceholderTextureLayered"_L1, ""_L1}, {"PlaceholderMaterial"_L1, "Material"_L1, ""_L1},
    {"PlaceholderMesh"_L1, "Mesh"_L1, ""_L1}, {"PlaceholderTexture2D"_L1, "Texture2D"_L1, ""_L1},
    {"PlaceholderTexture2DArray"_L1, "PlaceholderTextureLayered"_L1, ""_L1}, {"PlaceholderTexture3D"_L1, "Texture3D"_L1, ""_L1},
    {"PlaceholderTextureLayered"_L1, "TextureLayered"_L1, ""_L1}, {"PlaneMesh"_L1, "PrimitiveMesh"_L1, ""_L1},
    {"PointLight2D"_L1, "Light2D"_L1, ""_L1}, {"PointMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"Polygon2D"_L1, "Node2D"_L1, ""_L1},
    {"PolygonOccluder3D"_L1, "Occluder3D"_L1, ""_L1}, {"PolygonPathFinder"_L1, "Resource"_L1, ""_L1}, {"Popup"_L1, "Window"_L1, ""_L1},
    {"PopupMenu"_L1, "Popup"_L1, ""_L1}, {"PopupPanel"_L1, "Popup"_L1, ""_L1}, {"PortableCompressedTexture2D"_L1, "Texture2D"_L1, ""_L1},
    {"PrimitiveMesh"_L1, "Mesh"_L1, "_create_mesh_array"_L1}, {"PrismMesh"_L1, "PrimitiveMesh"_L1, ""_L1},
    {"ProceduralSkyMaterial"_L1, "Material"_L1, ""_L1}, {"ProgressBar"_L1, "Range"_L1, ""_L1}, {"ProjectSettings"_L1, "Object"_L1, ""_L1},
    {"PropertyTweener"_L1, "Tweener"_L1, ""_L1}, {"QuadMesh"_L1, "PlaneMesh"_L1, ""_L1}, {"QuadOccluder3D"_L1, "Occluder3D"_L1, ""_L1},
    {"RDAccelerationStructureGeometry"_L1, "RefCounted"_L1, ""_L1}, {"RDAccelerationStructureInstance"_L1, "RefCounted"_L1, ""_L1},
    {"RDAttachmentFormat"_L1, "RefCounted"_L1, ""_L1}, {"RDFramebufferPass"_L1, "RefCounted"_L1, ""_L1}, {"RDHitGroup"_L1, "RefCounted"_L1, ""_L1},
    {"RDPipelineColorBlendState"_L1, "RefCounted"_L1, ""_L1}, {"RDPipelineColorBlendStateAttachment"_L1, "RefCounted"_L1, ""_L1},
    {"RDPipelineDepthStencilState"_L1, "RefCounted"_L1, ""_L1}, {"RDPipelineMultisampleState"_L1, "RefCounted"_L1, ""_L1},
    {"RDPipelineRasterizationState"_L1, "RefCounted"_L1, ""_L1}, {"RDPipelineShader"_L1, "RefCounted"_L1, ""_L1},
    {"RDPipelineSpecializationConstant"_L1, "RefCounted"_L1, ""_L1}, {"RDSamplerState"_L1, "RefCounted"_L1, ""_L1},
    {"RDShaderFile"_L1, "Resource"_L1, ""_L1}, {"RDShaderSPIRV"_L1, "Resource"_L1, ""_L1}, {"RDShaderSource"_L1, "RefCounted"_L1, ""_L1},
    {"RDTextureFormat"_L1, "RefCounted"_L1, ""_L1}, {"RDTextureView"_L1, "RefCounted"_L1, ""_L1}, {"RDUniform"_L1, "RefCounted"_L1, ""_L1},
    {"RDVertexAttribute"_L1, "RefCounted"_L1, ""_L1}, {"RandomNumberGenerator"_L1, "RefCounted"_L1, ""_L1},
    {"Range"_L1, "Control"_L1, "_value_changed"_L1}, {"RayCast2D"_L1, "Node2D"_L1, ""_L1}, {"RayCast3D"_L1, "Node3D"_L1, ""_L1},
    {"RectangleShape2D"_L1, "Shape2D"_L1, ""_L1}, {"RefCounted"_L1, "Object"_L1, ""_L1}, {"ReferenceRect"_L1, "Control"_L1, ""_L1},
    {"ReflectionProbe"_L1, "VisualInstance3D"_L1, ""_L1}, {"RegEx"_L1, "RefCounted"_L1, ""_L1}, {"RegExMatch"_L1, "RefCounted"_L1, ""_L1},
    {"RemoteTransform2D"_L1, "Node2D"_L1, ""_L1}, {"RemoteTransform3D"_L1, "Node3D"_L1, ""_L1}, {"RenderData"_L1, "Object"_L1, ""_L1},
    {"RenderDataExtension"_L1, "RenderData"_L1, "_get_camera_attributes _get_environment _get_render_scene_buffers _get_render_scene_data"_L1},
    {"RenderDataRD"_L1, "RenderData"_L1, ""_L1}, {"RenderSceneBuffers"_L1, "RefCounted"_L1, ""_L1},
    {"RenderSceneBuffersConfiguration"_L1, "RefCounted"_L1, ""_L1},
    {"RenderSceneBuffersExtension"_L1, "RenderSceneBuffers"_L1, "_configure _set_anisotropic_filtering_level _set_fsr_sharpness _set_texture_mipmap_bias _set_use_debanding"_L1},
    {"RenderSceneBuffersRD"_L1, "RenderSceneBuffers"_L1, ""_L1}, {"RenderSceneData"_L1, "Object"_L1, ""_L1},
    {"RenderSceneDataExtension"_L1, "RenderSceneData"_L1, "_get_cam_projection _get_cam_transform _get_uniform_buffer _get_view_count _get_view_eye_offset _get_view_projection"_L1},
    {"RenderSceneDataRD"_L1, "RenderSceneData"_L1, ""_L1}, {"RenderingDevice"_L1, "Object"_L1, ""_L1}, {"RenderingServer"_L1, "Object"_L1, ""_L1},
    {"Resource"_L1, "RefCounted"_L1, "_get_rid _reset_state _set_path_cache _setup_local_to_scene"_L1},
    {"ResourceFormatLoader"_L1, "RefCounted"_L1, "_exists _get_classes_used _get_dependencies _get_recognized_extensions _get_resource_script_class _get_resource_type _get_resource_uid _handles_type _load _recognize_path _rename_dependencies"_L1},
    {"ResourceFormatSaver"_L1, "RefCounted"_L1, "_get_recognized_extensions _recognize _recognize_path _save _set_uid"_L1},
    {"ResourceImporter"_L1, "RefCounted"_L1, "_get_build_dependencies"_L1}, {"ResourceImporterBMFont"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterBitMap"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterCSVTranslation"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterDynamicFont"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterImage"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterImageFont"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterLayeredTexture"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterMP3"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterOBJ"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterOggVorbis"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterSVG"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterScene"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterShaderFile"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterTexture"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceImporterTextureAtlas"_L1, "ResourceImporter"_L1, ""_L1},
    {"ResourceImporterWAV"_L1, "ResourceImporter"_L1, ""_L1}, {"ResourceLoader"_L1, "Object"_L1, ""_L1}, {"ResourcePreloader"_L1, "Node"_L1, ""_L1},
    {"ResourceSaver"_L1, "Object"_L1, ""_L1}, {"ResourceUID"_L1, "Object"_L1, ""_L1}, {"RetargetModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"RibbonTrailMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"RichTextEffect"_L1, "Resource"_L1, "_process_custom_fx"_L1},
    {"RichTextLabel"_L1, "Control"_L1, ""_L1}, {"RigidBody2D"_L1, "PhysicsBody2D"_L1, "_integrate_forces"_L1},
    {"RigidBody3D"_L1, "PhysicsBody3D"_L1, "_integrate_forces"_L1}, {"RootMotionView"_L1, "VisualInstance3D"_L1, ""_L1},
    {"SceneMultiplayer"_L1, "MultiplayerAPI"_L1, ""_L1}, {"SceneReplicationConfig"_L1, "Resource"_L1, ""_L1},
    {"SceneState"_L1, "RefCounted"_L1, ""_L1}, {"SceneTree"_L1, "MainLoop"_L1, ""_L1}, {"SceneTreeTimer"_L1, "RefCounted"_L1, ""_L1},
    {"Script"_L1, "Resource"_L1, ""_L1}, {"ScriptBacktrace"_L1, "RefCounted"_L1, ""_L1}, {"ScriptCreateDialog"_L1, "ConfirmationDialog"_L1, ""_L1},
    {"ScriptEditor"_L1, "PanelContainer"_L1, ""_L1}, {"ScriptEditorBase"_L1, "VBoxContainer"_L1, ""_L1},
    {"ScriptExtension"_L1, "Script"_L1, "_can_instantiate _editor_can_reload_from_file _get_base_script _get_class_icon_path _get_constants _get_doc_class_name _get_documentation _get_global_name _get_instance_base_type _get_language _get_member_line _get_members _get_method_info _get_property_default_value _get_rpc_config _get_script_method_argument_count _get_script_method_list _get_script_property_list _get_script_signal_list _get_source_code _has_method _has_property_default_value _has_script_signal _has_source_code _has_static_method _inherits_script _instance_create _instance_has _is_abstract _is_placeholder_fallback_enabled _is_tool _is_valid _placeholder_erased _placeholder_instance_create _reload _set_source_code _update_exports"_L1},
    {"ScriptLanguage"_L1, "Object"_L1, ""_L1},
    {"ScriptLanguageExtension"_L1, "ScriptLanguage"_L1, "_add_global_constant _add_named_global_constant _auto_indent_code _can_inherit_from_file _can_make_function _complete_code _create_script _debug_get_current_stack_info _debug_get_error _debug_get_globals _debug_get_stack_level_count _debug_get_stack_level_function _debug_get_stack_level_instance _debug_get_stack_level_line _debug_get_stack_level_locals _debug_get_stack_level_members _debug_get_stack_level_source _debug_parse_stack_level_expression _find_function _finish _frame _get_built_in_templates _get_comment_delimiters _get_doc_comment_delimiters _get_extension _get_global_class_name _get_name _get_public_annotations _get_public_constants _get_public_functions _get_recognized_extensions _get_reserved_words _get_string_delimiters _get_type _handles_global_class_type _has_named_classes _init _is_control_flow_keyword _is_using_templates _lookup_code _make_function _make_template _open_in_external_editor _overrides_external_editor _preferred_file_name_casing _profiling_get_accumulated_data _profiling_get_frame_data _profiling_set_save_native_calls _profiling_start _profiling_stop _reload_all_scripts _reload_scripts _reload_tool_script _remove_named_global_constant _supports_builtin_mode _supports_documentation _thread_enter _thread_exit _validate _validate_path"_L1},
    {"ScrollBar"_L1, "Range"_L1, ""_L1}, {"ScrollContainer"_L1, "Container"_L1, ""_L1}, {"SegmentShape2D"_L1, "Shape2D"_L1, ""_L1},
    {"Semaphore"_L1, "RefCounted"_L1, ""_L1}, {"SeparationRayShape2D"_L1, "Shape2D"_L1, ""_L1}, {"SeparationRayShape3D"_L1, "Shape3D"_L1, ""_L1},
    {"Separator"_L1, "Control"_L1, ""_L1}, {"Shader"_L1, "Resource"_L1, ""_L1}, {"ShaderGlobalsOverride"_L1, "Node"_L1, ""_L1},
    {"ShaderInclude"_L1, "Resource"_L1, ""_L1}, {"ShaderIncludeDB"_L1, "Object"_L1, ""_L1}, {"ShaderMaterial"_L1, "Material"_L1, ""_L1},
    {"Shape2D"_L1, "Resource"_L1, ""_L1}, {"Shape3D"_L1, "Resource"_L1, ""_L1}, {"ShapeCast2D"_L1, "Node2D"_L1, ""_L1},
    {"ShapeCast3D"_L1, "Node3D"_L1, ""_L1}, {"Shortcut"_L1, "Resource"_L1, ""_L1}, {"Skeleton2D"_L1, "Node2D"_L1, ""_L1},
    {"Skeleton3D"_L1, "Node3D"_L1, ""_L1}, {"SkeletonIK3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"SkeletonModification2D"_L1, "Resource"_L1, "_draw_editor_gizmo _execute _setup_modification"_L1},
    {"SkeletonModification2DCCDIK"_L1, "SkeletonModification2D"_L1, ""_L1}, {"SkeletonModification2DFABRIK"_L1, "SkeletonModification2D"_L1, ""_L1},
    {"SkeletonModification2DJiggle"_L1, "SkeletonModification2D"_L1, ""_L1}, {"SkeletonModification2DLookAt"_L1, "SkeletonModification2D"_L1, ""_L1},
    {"SkeletonModification2DPhysicalBones"_L1, "SkeletonModification2D"_L1, ""_L1},
    {"SkeletonModification2DStackHolder"_L1, "SkeletonModification2D"_L1, ""_L1},
    {"SkeletonModification2DTwoBoneIK"_L1, "SkeletonModification2D"_L1, ""_L1}, {"SkeletonModificationStack2D"_L1, "Resource"_L1, ""_L1},
    {"SkeletonModifier3D"_L1, "Node3D"_L1, "_process_modification _process_modification_with_delta _skeleton_changed _validate_bone_names"_L1},
    {"SkeletonProfile"_L1, "Resource"_L1, ""_L1}, {"SkeletonProfileHumanoid"_L1, "SkeletonProfile"_L1, ""_L1}, {"Skin"_L1, "Resource"_L1, ""_L1},
    {"SkinReference"_L1, "RefCounted"_L1, ""_L1}, {"Sky"_L1, "Resource"_L1, ""_L1}, {"Slider"_L1, "Range"_L1, ""_L1},
    {"SliderJoint3D"_L1, "Joint3D"_L1, ""_L1}, {"SocketServer"_L1, "RefCounted"_L1, ""_L1}, {"SoftBody3D"_L1, "MeshInstance3D"_L1, ""_L1},
    {"SphereMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"SphereOccluder3D"_L1, "Occluder3D"_L1, ""_L1}, {"SphereShape3D"_L1, "Shape3D"_L1, ""_L1},
    {"SpinBox"_L1, "Range"_L1, ""_L1}, {"SplineIK3D"_L1, "ChainIK3D"_L1, ""_L1}, {"SplitContainer"_L1, "Container"_L1, ""_L1},
    {"SpotLight3D"_L1, "Light3D"_L1, ""_L1}, {"SpringArm3D"_L1, "Node3D"_L1, ""_L1}, {"SpringBoneCollision3D"_L1, "Node3D"_L1, ""_L1},
    {"SpringBoneCollisionCapsule3D"_L1, "SpringBoneCollision3D"_L1, ""_L1}, {"SpringBoneCollisionPlane3D"_L1, "SpringBoneCollision3D"_L1, ""_L1},
    {"SpringBoneCollisionSphere3D"_L1, "SpringBoneCollision3D"_L1, ""_L1}, {"SpringBoneSimulator3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"Sprite2D"_L1, "Node2D"_L1, ""_L1}, {"Sprite3D"_L1, "SpriteBase3D"_L1, ""_L1}, {"SpriteBase3D"_L1, "GeometryInstance3D"_L1, ""_L1},
    {"SpriteFrames"_L1, "Resource"_L1, ""_L1}, {"StandardMaterial3D"_L1, "BaseMaterial3D"_L1, ""_L1}, {"StaticBody2D"_L1, "PhysicsBody2D"_L1, ""_L1},
    {"StaticBody3D"_L1, "PhysicsBody3D"_L1, ""_L1}, {"StatusIndicator"_L1, "Node"_L1, ""_L1}, {"StreamPeer"_L1, "RefCounted"_L1, ""_L1},
    {"StreamPeerBuffer"_L1, "StreamPeer"_L1, ""_L1},
    {"StreamPeerExtension"_L1, "StreamPeer"_L1, "_get_available_bytes _get_data _get_partial_data _put_data _put_partial_data"_L1},
    {"StreamPeerGZIP"_L1, "StreamPeer"_L1, ""_L1}, {"StreamPeerSocket"_L1, "StreamPeer"_L1, ""_L1},
    {"StreamPeerTCP"_L1, "StreamPeerSocket"_L1, ""_L1}, {"StreamPeerTLS"_L1, "StreamPeer"_L1, ""_L1},
    {"StreamPeerUDS"_L1, "StreamPeerSocket"_L1, ""_L1}, {"StyleBox"_L1, "Resource"_L1, "_draw _get_draw_rect _get_minimum_size _test_mask"_L1},
    {"StyleBoxEmpty"_L1, "StyleBox"_L1, ""_L1}, {"StyleBoxFlat"_L1, "StyleBox"_L1, ""_L1}, {"StyleBoxLine"_L1, "StyleBox"_L1, ""_L1},
    {"StyleBoxTexture"_L1, "StyleBox"_L1, ""_L1}, {"SubViewport"_L1, "Viewport"_L1, ""_L1},
    {"SubViewportContainer"_L1, "Container"_L1, "_propagate_input_event"_L1}, {"SubtweenTweener"_L1, "Tweener"_L1, ""_L1},
    {"SurfaceTool"_L1, "RefCounted"_L1, ""_L1},
    {"SyntaxHighlighter"_L1, "Resource"_L1, "_clear_highlighting_cache _get_line_syntax_highlighting _update_cache"_L1},
    {"SystemFont"_L1, "Font"_L1, ""_L1}, {"TCPServer"_L1, "SocketServer"_L1, ""_L1}, {"TLSOptions"_L1, "RefCounted"_L1, ""_L1},
    {"TabBar"_L1, "Control"_L1, ""_L1}, {"TabContainer"_L1, "Container"_L1, ""_L1},
    {"TextEdit"_L1, "Control"_L1, "_backspace _copy _cut _handle_unicode_input _paste _paste_primary_clipboard"_L1},
    {"TextLine"_L1, "RefCounted"_L1, ""_L1}, {"TextMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"TextParagraph"_L1, "RefCounted"_L1, ""_L1},
    {"TextServer"_L1, "RefCounted"_L1, ""_L1}, {"TextServerAdvanced"_L1, "TextServerExtension"_L1, ""_L1},
    {"TextServerDummy"_L1, "TextServerExtension"_L1, ""_L1},
    {"TextServerExtension"_L1, "TextServer"_L1, "_cleanup _create_font _create_font_linked_variation _create_shaped_text _draw_hex_code_box _font_clear_glyphs _font_clear_kerning_map _font_clear_size_cache _font_clear_system_fallback_cache _font_clear_textures _font_draw_glyph _font_draw_glyph_outline _font_get_antialiasing _font_get_ascent _font_get_baseline_offset _font_get_char_from_glyph_index _font_get_descent _font_get_disable_embedded_bitmaps _font_get_embolden _font_get_face_count _font_get_face_index _font_get_fixed_size _font_get_fixed_size_scale_mode _font_get_generate_mipmaps _font_get_global_oversampling _font_get_glyph_advance _font_get_glyph_contours _font_get_glyph_index _font_get_glyph_list _font_get_glyph_offset _font_get_glyph_size _font_get_glyph_texture_idx _font_get_glyph_texture_rid _font_get_glyph_texture_size _font_get_glyph_uv_rect _font_get_hinting _font_get_keep_rounding_remainders _font_get_kerning _font_get_kerning_list _font_get_language_support_override _font_get_language_support_overrides _font_get_msdf_pixel_range _font_get_msdf_size _font_get_name _font_get_opentype_feature_overrides _font_get_ot_name_strings _font_get_oversampling _font_get_palette_colors _font_get_palette_count _font_get_palette_custom_colors _font_get_palette_name _font_get_scale _font_get_script_support_override _font_get_script_support_overrides _font_get_size_cache_info _font_get_size_cache_list _font_get_spacing _font_get_stretch _font_get_style _font_get_style_name _font_get_subpixel_positioning _font_get_supported_chars _font_get_supported_glyphs _font_get_texture_count _font_get_texture_image _font_get_texture_offsets _font_get_transform _font_get_underline_position _font_get_underline_thickness _font_get_used_palette _font_get_variation_coordinates _font_get_weight _font_has_char _font_is_allow_system_fallback _font_is_force_autohinter _font_is_language_supported _font_is_modulate_color_glyphs _font_is_multichannel_signed_distance_field _font_is_script_supported _font_remove_glyph _font_remove_kerning _font_remove_language_support_override _font_remove_script_support_override _font_remove_size_cache _font_remove_texture _font_render_glyph _font_render_range _font_set_allow_system_fallback _font_set_antialiasing _font_set_ascent _font_set_baseline_offset _font_set_data _font_set_data_ptr _font_set_descent _font_set_disable_embedded_bitmaps _font_set_embolden _font_set_face_index _font_set_fixed_size _font_set_fixed_size_scale_mode _font_set_force_autohinter _font_set_generate_mipmaps _font_set_global_oversampling _font_set_glyph_advance _font_set_glyph_offset _font_set_glyph_size _font_set_glyph_texture_idx _font_set_glyph_uv_rect _font_set_hinting _font_set_keep_rounding_remainders _font_set_kerning _font_set_language_support_override _font_set_modulate_color_glyphs _font_set_msdf_pixel_range _font_set_msdf_size _font_set_multichannel_signed_distance_field _font_set_name _font_set_opentype_feature_overrides _font_set_oversampling _font_set_palette_custom_colors _font_set_scale _font_set_script_support_override _font_set_spacing _font_set_stretch _font_set_style _font_set_style_name _font_set_subpixel_positioning _font_set_texture_image _font_set_texture_offsets _font_set_transform _font_set_underline_position _font_set_underline_thickness _font_set_used_palette _font_set_variation_coordinates _font_set_weight _font_supported_feature_list _font_supported_variation_list _format_number _free_rid _get_features _get_hex_code_box_size _get_name _get_support_data _get_support_data_filename _get_support_data_info _has _has_feature _is_confusable _is_locale_right_to_left _is_locale_using_support_data _is_valid_identifier _is_valid_letter _load_support_data _name_to_tag _parse_number _parse_structured_text _percent_sign _reference_oversampling_level _save_support_data _shaped_get_run_count _shaped_get_run_direction _shaped_get_run_font_rid _shaped_get_run_font_size _shaped_get_run_glyph_range _shaped_get_run_language _shaped_get_run_object _shaped_get_run_range _shaped_get_run_text _shaped_get_span_count _shaped_get_span_embedded_object _shaped_get_span_meta _shaped_get_span_object _shaped_get_span_text _shaped_get_text _shaped_set_span_update_font _shaped_text_add_object _shaped_text_add_string _shaped_text_clear _shaped_text_closest_character_pos _shaped_text_draw _shaped_text_draw_outline _shaped_text_duplicate _shaped_text_fit_to_width _shaped_text_get_ascent _shaped_text_get_carets _shaped_text_get_character_breaks _shaped_text_get_custom_ellipsis _shaped_text_get_custom_punctuation _shaped_text_get_descent _shaped_text_get_direction _shaped_text_get_dominant_direction_in_range _shaped_text_get_ellipsis_glyph_count _shaped_text_get_ellipsis_glyphs _shaped_text_get_ellipsis_pos _shaped_text_get_glyph_count _shaped_text_get_glyphs _shaped_text_get_grapheme_bounds _shaped_text_get_inferred_direction _shaped_text_get_line_breaks _shaped_text_get_line_breaks_adv _shaped_text_get_object_glyph _shaped_text_get_object_range _shaped_text_get_object_rect _shaped_text_get_objects _shaped_text_get_orientation _shaped_text_get_parent _shaped_text_get_preserve_control _shaped_text_get_preserve_invalid _shaped_text_get_range _shaped_text_get_selection _shaped_text_get_size _shaped_text_get_spacing _shaped_text_get_trim_pos _shaped_text_get_underline_position _shaped_text_get_underline_thickness _shaped_text_get_width _shaped_text_get_word_breaks _shaped_text_has_object _shaped_text_hit_test_grapheme _shaped_text_hit_test_position _shaped_text_is_ready _shaped_text_next_character_pos _shaped_text_next_grapheme_pos _shaped_text_overrun_trim_to_width _shaped_text_prev_character_pos _shaped_text_prev_grapheme_pos _shaped_text_resize_object _shaped_text_set_bidi_override _shaped_text_set_custom_ellipsis _shaped_text_set_custom_punctuation _shaped_text_set_direction _shaped_text_set_orientation _shaped_text_set_preserve_control _shaped_text_set_preserve_invalid _shaped_text_set_spacing _shaped_text_shape _shaped_text_sort_logical _shaped_text_substr _shaped_text_tab_align _shaped_text_update_breaks _shaped_text_update_justification_ops _spoof_check _string_get_character_breaks _string_get_word_breaks _string_to_lower _string_to_title _string_to_upper _strip_diacritics _tag_to_name _unreference_oversampling_level"_L1},
    {"TextServerManager"_L1, "Object"_L1, ""_L1}, {"Texture"_L1, "Resource"_L1, ""_L1},
    {"Texture2D"_L1, "Texture"_L1, "_draw _draw_rect _draw_rect_region _get_format _get_height _get_image _get_mipmap_count _get_width _has_alpha _has_mipmaps _is_pixel_opaque"_L1},
    {"Texture2DArray"_L1, "ImageTextureLayered"_L1, ""_L1}, {"Texture2DArrayRD"_L1, "TextureLayeredRD"_L1, ""_L1},
    {"Texture2DRD"_L1, "Texture2D"_L1, ""_L1},
    {"Texture3D"_L1, "Texture"_L1, "_get_data _get_depth _get_format _get_height _get_width _has_mipmaps"_L1},
    {"Texture3DRD"_L1, "Texture3D"_L1, ""_L1}, {"TextureButton"_L1, "BaseButton"_L1, ""_L1},
    {"TextureCubemapArrayRD"_L1, "TextureLayeredRD"_L1, ""_L1}, {"TextureCubemapRD"_L1, "TextureLayeredRD"_L1, ""_L1},
    {"TextureLayered"_L1, "Texture"_L1, "_get_format _get_height _get_layer_data _get_layered_type _get_layers _get_width _has_mipmaps"_L1},
    {"TextureLayeredRD"_L1, "TextureLayered"_L1, ""_L1}, {"TextureProgressBar"_L1, "Range"_L1, ""_L1}, {"TextureRect"_L1, "Control"_L1, ""_L1},
    {"Theme"_L1, "Resource"_L1, ""_L1}, {"ThemeDB"_L1, "Object"_L1, ""_L1}, {"Thread"_L1, "RefCounted"_L1, ""_L1},
    {"TileData"_L1, "Object"_L1, ""_L1}, {"TileMap"_L1, "Node2D"_L1, "_tile_data_runtime_update _use_tile_data_runtime_update"_L1},
    {"TileMapLayer"_L1, "Node2D"_L1, "_tile_data_runtime_update _update_cells _use_tile_data_runtime_update"_L1},
    {"TileMapPattern"_L1, "Resource"_L1, ""_L1}, {"TileSet"_L1, "Resource"_L1, ""_L1}, {"TileSetAtlasSource"_L1, "TileSetSource"_L1, ""_L1},
    {"TileSetScenesCollectionSource"_L1, "TileSetSource"_L1, ""_L1}, {"TileSetSource"_L1, "Resource"_L1, ""_L1}, {"Time"_L1, "Object"_L1, ""_L1},
    {"Timer"_L1, "Node"_L1, ""_L1}, {"TorusMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"TouchScreenButton"_L1, "Node2D"_L1, ""_L1},
    {"Translation"_L1, "Resource"_L1, "_get_message _get_plural_message"_L1}, {"TranslationDomain"_L1, "RefCounted"_L1, ""_L1},
    {"TranslationServer"_L1, "Object"_L1, ""_L1}, {"Tree"_L1, "Control"_L1, ""_L1}, {"TreeItem"_L1, "Object"_L1, ""_L1},
    {"TriangleMesh"_L1, "RefCounted"_L1, ""_L1}, {"TubeTrailMesh"_L1, "PrimitiveMesh"_L1, ""_L1}, {"Tween"_L1, "RefCounted"_L1, ""_L1},
    {"Tweener"_L1, "RefCounted"_L1, ""_L1}, {"TwoBoneIK3D"_L1, "IKModifier3D"_L1, ""_L1}, {"UDPServer"_L1, "RefCounted"_L1, ""_L1},
    {"UDSServer"_L1, "SocketServer"_L1, ""_L1}, {"UPNP"_L1, "RefCounted"_L1, ""_L1}, {"UPNPDevice"_L1, "RefCounted"_L1, ""_L1},
    {"UndoRedo"_L1, "Object"_L1, ""_L1}, {"UniformSetCacheRD"_L1, "Object"_L1, ""_L1}, {"VBoxContainer"_L1, "BoxContainer"_L1, ""_L1},
    {"VFlowContainer"_L1, "FlowContainer"_L1, ""_L1}, {"VScrollBar"_L1, "ScrollBar"_L1, ""_L1}, {"VSeparator"_L1, "Separator"_L1, ""_L1},
    {"VSlider"_L1, "Slider"_L1, ""_L1}, {"VSplitContainer"_L1, "SplitContainer"_L1, ""_L1}, {"VehicleBody3D"_L1, "RigidBody3D"_L1, ""_L1},
    {"VehicleWheel3D"_L1, "Node3D"_L1, ""_L1}, {"VideoStream"_L1, "Resource"_L1, "_instantiate_playback"_L1},
    {"VideoStreamPlayback"_L1, "Resource"_L1, "_get_channels _get_length _get_mix_rate _get_playback_position _get_texture _is_paused _is_playing _play _seek _set_audio_track _set_paused _stop _update"_L1},
    {"VideoStreamPlayer"_L1, "Control"_L1, ""_L1}, {"VideoStreamTheora"_L1, "VideoStream"_L1, ""_L1}, {"Viewport"_L1, "Node"_L1, ""_L1},
    {"ViewportTexture"_L1, "Texture2D"_L1, ""_L1}, {"VirtualJoystick"_L1, "Control"_L1, ""_L1},
    {"VisibleOnScreenEnabler2D"_L1, "VisibleOnScreenNotifier2D"_L1, ""_L1}, {"VisibleOnScreenEnabler3D"_L1, "VisibleOnScreenNotifier3D"_L1, ""_L1},
    {"VisibleOnScreenNotifier2D"_L1, "Node2D"_L1, ""_L1}, {"VisibleOnScreenNotifier3D"_L1, "VisualInstance3D"_L1, ""_L1},
    {"VisualInstance3D"_L1, "Node3D"_L1, "_get_aabb"_L1}, {"VisualShader"_L1, "Shader"_L1, ""_L1}, {"VisualShaderNode"_L1, "Resource"_L1, ""_L1},
    {"VisualShaderNodeBillboard"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeBooleanConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeBooleanParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1}, {"VisualShaderNodeClamp"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeColorConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1}, {"VisualShaderNodeColorFunc"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeColorOp"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeColorParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeComment"_L1, "VisualShaderNodeFrame"_L1, ""_L1}, {"VisualShaderNodeCompare"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeConstant"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeCubemap"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeCubemapParameter"_L1, "VisualShaderNodeTextureParameter"_L1, ""_L1},
    {"VisualShaderNodeCurveTexture"_L1, "VisualShaderNodeResizableBase"_L1, ""_L1},
    {"VisualShaderNodeCurveXYZTexture"_L1, "VisualShaderNodeResizableBase"_L1, ""_L1},
    {"VisualShaderNodeCustom"_L1, "VisualShaderNode"_L1, "_get_category _get_code _get_default_input_port _get_description _get_func_code _get_global_code _get_input_port_count _get_input_port_default_value _get_input_port_name _get_input_port_type _get_name _get_output_port_count _get_output_port_name _get_output_port_type _get_property_count _get_property_default_index _get_property_name _get_property_options _get_return_icon_type _is_available _is_highend"_L1},
    {"VisualShaderNodeDerivativeFunc"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeDeterminant"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeDistanceFade"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeDotProduct"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeExpression"_L1, "VisualShaderNodeGroupBase"_L1, ""_L1},
    {"VisualShaderNodeFaceForward"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeFloatConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1}, {"VisualShaderNodeFloatFunc"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeFloatOp"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeFloatParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeFrame"_L1, "VisualShaderNodeResizableBase"_L1, ""_L1}, {"VisualShaderNodeFresnel"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeGlobalExpression"_L1, "VisualShaderNodeExpression"_L1, ""_L1},
    {"VisualShaderNodeGroupBase"_L1, "VisualShaderNodeResizableBase"_L1, ""_L1}, {"VisualShaderNodeIf"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeInput"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeIntConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeIntFunc"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeIntOp"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeIntParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1}, {"VisualShaderNodeIs"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeLinearSceneDepth"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeMix"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeMultiplyAdd"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeOuterProduct"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeOutput"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeParameter"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParameterRef"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeParticleAccelerator"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParticleBoxEmitter"_L1, "VisualShaderNodeParticleEmitter"_L1, ""_L1},
    {"VisualShaderNodeParticleConeVelocity"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeParticleEmit"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParticleEmitter"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParticleMeshEmitter"_L1, "VisualShaderNodeParticleEmitter"_L1, ""_L1},
    {"VisualShaderNodeParticleMultiplyByAxisAngle"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParticleOutput"_L1, "VisualShaderNodeOutput"_L1, ""_L1},
    {"VisualShaderNodeParticleRandomness"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeParticleRingEmitter"_L1, "VisualShaderNodeParticleEmitter"_L1, ""_L1},
    {"VisualShaderNodeParticleSphereEmitter"_L1, "VisualShaderNodeParticleEmitter"_L1, ""_L1},
    {"VisualShaderNodeProximityFade"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeRandomRange"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeRemap"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeReroute"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeResizableBase"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeRotationByAxis"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeSDFRaymarch"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeSDFToScreenUV"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeSample3D"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeScreenNormalWorldSpace"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeScreenUVToSDF"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeSmoothStep"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeStep"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeSwitch"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeTexture"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeTexture2DArray"_L1, "VisualShaderNodeSample3D"_L1, ""_L1},
    {"VisualShaderNodeTexture2DArrayParameter"_L1, "VisualShaderNodeTextureParameter"_L1, ""_L1},
    {"VisualShaderNodeTexture2DParameter"_L1, "VisualShaderNodeTextureParameter"_L1, ""_L1},
    {"VisualShaderNodeTexture3D"_L1, "VisualShaderNodeSample3D"_L1, ""_L1},
    {"VisualShaderNodeTexture3DParameter"_L1, "VisualShaderNodeTextureParameter"_L1, ""_L1},
    {"VisualShaderNodeTextureParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeTextureParameterTriplanar"_L1, "VisualShaderNodeTextureParameter"_L1, ""_L1},
    {"VisualShaderNodeTextureSDF"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeTextureSDFNormal"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeTransformCompose"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeTransformConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeTransformDecompose"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeTransformFunc"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeTransformOp"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeTransformParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeTransformVecMult"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeUIntConstant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeUIntFunc"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeUIntOp"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeUIntParameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1}, {"VisualShaderNodeUVFunc"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeUVPolarCoord"_L1, "VisualShaderNode"_L1, ""_L1}, {"VisualShaderNodeVarying"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeVaryingGetter"_L1, "VisualShaderNodeVarying"_L1, ""_L1},
    {"VisualShaderNodeVaryingSetter"_L1, "VisualShaderNodeVarying"_L1, ""_L1},
    {"VisualShaderNodeVec2Constant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeVec2Parameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeVec3Constant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeVec3Parameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1},
    {"VisualShaderNodeVec4Constant"_L1, "VisualShaderNodeConstant"_L1, ""_L1},
    {"VisualShaderNodeVec4Parameter"_L1, "VisualShaderNodeParameter"_L1, ""_L1}, {"VisualShaderNodeVectorBase"_L1, "VisualShaderNode"_L1, ""_L1},
    {"VisualShaderNodeVectorCompose"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorDecompose"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorDistance"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorFunc"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorLen"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorOp"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeVectorRefract"_L1, "VisualShaderNodeVectorBase"_L1, ""_L1},
    {"VisualShaderNodeWorldPositionFromDepth"_L1, "VisualShaderNode"_L1, ""_L1}, {"VoxelGI"_L1, "VisualInstance3D"_L1, ""_L1},
    {"VoxelGIData"_L1, "Resource"_L1, ""_L1}, {"WeakRef"_L1, "RefCounted"_L1, ""_L1}, {"WebRTCDataChannel"_L1, "PacketPeer"_L1, ""_L1},
    {"WebRTCDataChannelExtension"_L1, "WebRTCDataChannel"_L1, "_close _get_available_packet_count _get_buffered_amount _get_id _get_label _get_max_packet_life_time _get_max_packet_size _get_max_retransmits _get_packet _get_protocol _get_ready_state _get_write_mode _is_negotiated _is_ordered _poll _put_packet _set_write_mode _was_string_packet"_L1},
    {"WebRTCMultiplayerPeer"_L1, "MultiplayerPeer"_L1, ""_L1}, {"WebRTCPeerConnection"_L1, "RefCounted"_L1, ""_L1},
    {"WebRTCPeerConnectionExtension"_L1, "WebRTCPeerConnection"_L1, "_add_ice_candidate _close _create_data_channel _create_offer _get_connection_state _get_gathering_state _get_signaling_state _initialize _poll _set_local_description _set_remote_description"_L1},
    {"WebSocketMultiplayerPeer"_L1, "MultiplayerPeer"_L1, ""_L1}, {"WebSocketPeer"_L1, "PacketPeer"_L1, ""_L1},
    {"WebXRInterface"_L1, "XRInterface"_L1, ""_L1}, {"Window"_L1, "Viewport"_L1, "_get_contents_minimum_size"_L1},
    {"WorkerThreadPool"_L1, "Object"_L1, ""_L1}, {"World2D"_L1, "Resource"_L1, ""_L1}, {"World3D"_L1, "Resource"_L1, ""_L1},
    {"WorldBoundaryShape2D"_L1, "Shape2D"_L1, ""_L1}, {"WorldBoundaryShape3D"_L1, "Shape3D"_L1, ""_L1}, {"WorldEnvironment"_L1, "Node"_L1, ""_L1},
    {"X509Certificate"_L1, "Resource"_L1, ""_L1}, {"XMLParser"_L1, "RefCounted"_L1, ""_L1}, {"XRAnchor3D"_L1, "XRNode3D"_L1, ""_L1},
    {"XRBodyModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1}, {"XRBodyTracker"_L1, "XRPositionalTracker"_L1, ""_L1},
    {"XRCamera3D"_L1, "Camera3D"_L1, ""_L1}, {"XRController3D"_L1, "XRNode3D"_L1, ""_L1},
    {"XRControllerTracker"_L1, "XRPositionalTracker"_L1, ""_L1}, {"XRFaceModifier3D"_L1, "Node3D"_L1, ""_L1},
    {"XRFaceTracker"_L1, "XRTracker"_L1, ""_L1}, {"XRHandModifier3D"_L1, "SkeletonModifier3D"_L1, ""_L1},
    {"XRHandTracker"_L1, "XRPositionalTracker"_L1, ""_L1}, {"XRInterface"_L1, "RefCounted"_L1, ""_L1},
    {"XRInterfaceExtension"_L1, "XRInterface"_L1, "_end_frame _get_anchor_detection_is_enabled _get_camera_feed_id _get_camera_transform _get_capabilities _get_color_texture _get_depth_texture _get_name _get_play_area _get_play_area_mode _get_projection_for_view _get_render_target_size _get_suggested_pose_names _get_suggested_tracker_names _get_system_info _get_tracking_status _get_transform_for_view _get_velocity_texture _get_view_count _get_vrs_texture _get_vrs_texture_format _initialize _is_initialized _post_draw_viewport _pre_draw_viewport _pre_render _process _set_anchor_detection_is_enabled _set_play_area_mode _supports_play_area_mode _trigger_haptic_pulse _uninitialize"_L1},
    {"XRNode3D"_L1, "Node3D"_L1, ""_L1}, {"XROrigin3D"_L1, "Node3D"_L1, ""_L1}, {"XRPose"_L1, "RefCounted"_L1, ""_L1},
    {"XRPositionalTracker"_L1, "XRTracker"_L1, ""_L1}, {"XRServer"_L1, "Object"_L1, ""_L1}, {"XRTracker"_L1, "RefCounted"_L1, ""_L1},
    {"XRVRS"_L1, "Object"_L1, ""_L1}, {"ZIPPacker"_L1, "RefCounted"_L1, ""_L1}, {"ZIPReader"_L1, "RefCounted"_L1, ""_L1},
};

// What the engine calls on any script, since every one is an Object, though
// the API leaves them out (they are the scripting side's):
// https://docs.godotengine.org/en/stable/classes/class_object.html, and
// `_static_init`, GDScript's static constructor
// (https://docs.godotengine.org/en/stable/tutorials/scripting/gdscript/gdscript_basics.html).
constexpr QLatin1StringView GODOT_OBJECT_CALLBACKS[] = {
    "_init"_L1,
    "_static_init"_L1,
    "_notification"_L1,
    "_get"_L1,
    "_set"_L1,
    "_get_property_list"_L1,
    "_validate_property"_L1,
    "_property_can_revert"_L1,
    "_property_get_revert"_L1,
    "_to_string"_L1,
    "_iter_init"_L1,
    "_iter_next"_L1,
    "_iter_get"_L1,
};

// The class called `name` (a QStringView from the script, or a
// QLatin1StringView from the table: a class's parent).
template<typename Name>
const GodotClass *godotClass(Name name)
{
    for (const GodotClass &c : GODOT_CLASSES) {
        if (name == c.name) {
            return &c;
        }
    }
    return nullptr;
}

// Whether `name` is one of the words of `words`, which are split by spaces.
bool hasWord(QLatin1StringView words, QStringView name)
{
    for (QLatin1StringView word : QStringTokenizer(words, u' ')) {
        if (name == word) {
            return true;
        }
    }
    return false;
}

// The leading name of `text`: letters, digits and `_`.
QStringView leadingName(QStringView text)
{
    qsizetype end = 0;
    while (end < text.size() && (text.at(end).isLetterOrNumber() || text.at(end) == u'_')) {
        ++end;
    }
    return text.first(end);
}

// The engine's classes a GDScript file's code extends: the script's
// (`extends Node`, or `class_name Player extends Node` on one line) and its
// inner classes' (`class Front extends Control:`); and whether it extends
// another script too (a path in quotes, or a project's class_name), whose
// engine class this file cannot show.
struct Extended {
    QList<const GodotClass *> classes;
    bool unseen = false;
};

Extended extendedBy(const QString &text)
{
    Extended found;
    for (QStringView line : QStringTokenizer(text, u'\n')) {
        const QStringView start = trimStart(line);
        QStringView after;
        if (start.startsWith("extends"_L1) && start.size() > 7 && start.at(7).isSpace()) {
            after = start.sliced(7);
        } else if (start.startsWith("class_name "_L1) || start.startsWith("class "_L1)) {
            const qsizetype at = start.indexOf(" extends "_L1);
            if (at < 0) {
                continue;
            }
            after = start.sliced(at + 9);
        } else {
            continue;
        }
        if (const GodotClass *c = godotClass(leadingName(trimStart(after)))) {
            found.classes.append(c);
        } else {
            found.unseen = true;
        }
    }
    return found;
}

// extendedBy() of the last file asked about: the map asks about a file's
// definitions one after another, and a big script has hundreds (one in a Godot
// project has 30,000 lines). It is known by the text's own buffer, which
// the copy kept here holds on to, so no other text can be given that buffer
// while it is remembered. (A Spot made with a fresh copy of the text misses,
// and is only slower.)
const Extended &extendedByLast(const QString &text)
{
    thread_local QString last;
    thread_local Extended found;
    if (last.isNull() || last.constData() != text.constData() || last.size() != text.size()) {
        last = text;
        found = extendedBy(text);
    }
    return found;
}

// Whether the engine calls a method `name` of the GDScript file `text`: a
// virtual of a class its code extends, or of one of that class's ancestors.
// When it extends another script, a virtual of any class counts.
bool godotCalls(const QString &text, QStringView name)
{
    const Extended &extended = extendedByLast(text);
    for (const GodotClass *c : extended.classes) {
        for (; c; c = c->parent.isEmpty() ? nullptr : godotClass(c->parent)) {
            if (hasWord(c->virtuals, name)) {
                return true;
            }
        }
    }
    if (extended.unseen) {
        for (const GodotClass &c : GODOT_CLASSES) {
            if (hasWord(c.virtuals, name)) {
                return true;
            }
        }
    }
    return false;
}

QString godot(const Spot &spot)
{
    const QStringView name = spot.name;
    // Every virtual's name starts with `_`.
    if (!name.startsWith(u'_')) {
        return {};
    }
    if (listed(GODOT_OBJECT_CALLBACKS, name) || godotCalls(spot.text, name)) {
        return u"a Godot callback, called by the engine"_s;
    }
    // `_on_<node>_<signal>`: Godot's name for a signal's handler, the one its
    // editor gives a handler it connects in a scene (where only the scene
    // names it). Code connects them by name too (a Godot project's main.gd:
    // `sidebar.help_clicked.connect(_on_sidebar_help)`), so the reason says
    // no more than the name does.
    if (name.startsWith("_on_"_L1) && name.size() > 4) {
        return u"a signal's handler, by Godot's name for one"_s;
    }
    return {};
}

// ---- Unity (C#) ------------------------------------------------------

// The messages Unity sends a MonoBehaviour: it finds these methods by name,
// with no `override`.
// From https://docs.unity3d.com/ScriptReference/MonoBehaviour.html ("Messages").
constexpr QLatin1StringView UNITY_MESSAGES[] = {
    "Awake"_L1,
    "FixedUpdate"_L1,
    "LateUpdate"_L1,
    "OnAnimatorIK"_L1,
    "OnAnimatorMove"_L1,
    "OnApplicationFocus"_L1,
    "OnApplicationPause"_L1,
    "OnApplicationQuit"_L1,
    "OnAudioFilterRead"_L1,
    "OnBecameInvisible"_L1,
    "OnBecameVisible"_L1,
    "OnChildRectTransformDimensionsChange"_L1,
    "OnCollisionEnter"_L1,
    "OnCollisionEnter2D"_L1,
    "OnCollisionExit"_L1,
    "OnCollisionExit2D"_L1,
    "OnCollisionStay"_L1,
    "OnCollisionStay2D"_L1,
    "OnControllerColliderHit"_L1,
    "OnDestroy"_L1,
    "OnDisable"_L1,
    "OnDrawGizmos"_L1,
    "OnDrawGizmosSelected"_L1,
    "OnEnable"_L1,
    "OnGUI"_L1,
    "OnJointBreak"_L1,
    "OnJointBreak2D"_L1,
    "OnMouseDown"_L1,
    "OnMouseDrag"_L1,
    "OnMouseEnter"_L1,
    "OnMouseExit"_L1,
    "OnMouseOver"_L1,
    "OnMouseUp"_L1,
    "OnMouseUpAsButton"_L1,
    "OnParticleCollision"_L1,
    "OnParticleSystemStopped"_L1,
    "OnParticleTrigger"_L1,
    "OnParticleUpdateJobScheduled"_L1,
    "OnPostRender"_L1,
    "OnPreCull"_L1,
    "OnPreRender"_L1,
    "OnRenderImage"_L1,
    "OnRenderObject"_L1,
    "OnTransformChildrenChanged"_L1,
    "OnTransformParentChanged"_L1,
    "OnTriggerEnter"_L1,
    "OnTriggerEnter2D"_L1,
    "OnTriggerExit"_L1,
    "OnTriggerExit2D"_L1,
    "OnTriggerStay"_L1,
    "OnTriggerStay2D"_L1,
    "OnValidate"_L1,
    "OnWillRenderObject"_L1,
    "Reset"_L1,
    "Start"_L1,
    "Update"_L1,
};

QString unity(const Spot &spot)
{
    const bool unityFile = anyLineStarts(spot.text, "using UnityEngine"_L1);
    if (unityFile && spot.inClass && listed(UNITY_MESSAGES, spot.name)) {
        return u"a Unity message, called by the engine"_s;
    }
    return {};
}

// ---- JavaScript and TypeScript ---------------------------------------

// A custom element's lifecycle callbacks.
// From https://html.spec.whatwg.org/multipage/custom-elements.html
// (a custom element definition's lifecycle callbacks).
constexpr QLatin1StringView WEB_COMPONENTS[] = {
    "connectedCallback"_L1,
    "disconnectedCallback"_L1,
    "connectedMoveCallback"_L1,
    "adoptedCallback"_L1,
    "attributeChangedCallback"_L1,
    "formAssociatedCallback"_L1,
    "formDisabledCallback"_L1,
    "formResetCallback"_L1,
    "formStateRestoreCallback"_L1,
};

// What React calls on a class component.
// From https://react.dev/reference/react/Component
constexpr QLatin1StringView REACT[] = {
    "render"_L1,
    "componentDidMount"_L1,
    "componentDidUpdate"_L1,
    "componentWillUnmount"_L1,
    "componentDidCatch"_L1,
    "getSnapshotBeforeUpdate"_L1,
    "shouldComponentUpdate"_L1,
    "getDerivedStateFromProps"_L1,
    "getDerivedStateFromError"_L1,
    "UNSAFE_componentWillMount"_L1,
    "UNSAFE_componentWillReceiveProps"_L1,
    "UNSAFE_componentWillUpdate"_L1,
    "componentWillMount"_L1,
    "componentWillReceiveProps"_L1,
    "componentWillUpdate"_L1,
};

// Vue's lifecycle hooks in the Options API.
// From https://vuejs.org/api/options-lifecycle.html, with Vue 2's
// `beforeDestroy` and `destroyed` (https://v2.vuejs.org/v2/api/#Options-Lifecycle-Hooks).
constexpr QLatin1StringView VUE[] = {
    "beforeCreate"_L1,
    "created"_L1,
    "beforeMount"_L1,
    "mounted"_L1,
    "beforeUpdate"_L1,
    "updated"_L1,
    "beforeUnmount"_L1,
    "unmounted"_L1,
    "errorCaptured"_L1,
    "renderTracked"_L1,
    "renderTriggered"_L1,
    "activated"_L1,
    "deactivated"_L1,
    "serverPrefetch"_L1,
    "beforeDestroy"_L1,
    "destroyed"_L1,
};

// Angular's lifecycle hooks.
// From https://angular.dev/guide/components/lifecycle
constexpr QLatin1StringView ANGULAR[] = {
    "ngOnChanges"_L1,
    "ngOnInit"_L1,
    "ngDoCheck"_L1,
    "ngAfterContentInit"_L1,
    "ngAfterContentChecked"_L1,
    "ngAfterViewInit"_L1,
    "ngAfterViewChecked"_L1,
    "ngOnDestroy"_L1,
};

// What Lit calls on a LitElement in its update cycle, past the web component
// callbacks and `render` (React's list has it). Lit's `update` is left out:
// the name is too common to stand for Lit.
// From https://lit.dev/docs/components/lifecycle/
constexpr QLatin1StringView LIT[] = {
    "shouldUpdate"_L1,
    "willUpdate"_L1,
    "firstUpdated"_L1,
    "getUpdateComplete"_L1,
};

// What the language itself calls: `String(x)`, `JSON.stringify(x)`, `x + 1`.
// From https://developer.mozilla.org/en-US/docs/Web/JavaScript/Reference/Global_Objects/Object
// (`toString`, `valueOf`) and .../Global_Objects/JSON/stringify (`toJSON`).
constexpr QLatin1StringView LANGUAGE[] = {
    "toString"_L1,
    "toJSON"_L1,
    "valueOf"_L1,
};

// The script files' extensions, as Kognit's reason() matches them.
constexpr QLatin1StringView SCRIPTS[] = {
    "js"_L1, "mjs"_L1, "cjs"_L1, "jsx"_L1, "ts"_L1, "mts"_L1, "cts"_L1, "tsx"_L1,
};

QString script(const Spot &spot)
{
    if (!spot.inClass) {
        return {};
    }
    const QStringView name = spot.name;
    if (listed(WEB_COMPONENTS, name) || listed(REACT, name) || listed(VUE, name) || listed(ANGULAR, name) || listed(LIT, name)
        || listed(LANGUAGE, name)) {
        return u"a lifecycle method, called by the browser or the framework"_s;
    }
    return {};
}

}

QString reason(const Spot &spot)
{
    // What follows the last '.', or the whole path when there is none, as
    // Rust's rsplit('.').next() gives.
    const QString ext = spot.rel.section(u'.', -1);
    if (ext == "py"_L1) {
        return python(spot);
    }
    if (ext == "go"_L1) {
        return go(spot);
    }
    if (ext == "gd"_L1) {
        return godot(spot);
    }
    if (ext == "cs"_L1) {
        return unity(spot);
    }
    if (listed(SCRIPTS, ext)) {
        return script(spot);
    }
    return {};
}

}
