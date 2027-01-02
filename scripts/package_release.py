#!/usr/bin/env python3
"""Build and test a Raven archive without publishing anything.

The runtime-only archive deliberately excludes the optional host C++ SDK.
Run the exact archive smoke test outside the checkout with a reduced PATH.
"""
import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tarfile
import tempfile
import zipfile
import struct
import zlib


def run(argv, *, cwd, env=None, expected=None):
    result = subprocess.run([str(v) for v in argv], cwd=cwd, env=env,
                            capture_output=True, encoding="utf-8", errors="replace", timeout=60)
    if result.returncode != 0:
        raise RuntimeError(f"{argv}: exit {result.returncode}\n{result.stdout}\n{result.stderr}")
    output = result.stdout.strip()
    if expected is not None and output != expected:
        raise RuntimeError(f"{argv}: expected {expected!r}, got {output!r}\n{result.stderr}")
    return output


def isolated_env(home):
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("RAVEN_", "LD_", "DYLD_"))}
    env["HOME"] = str(home)
    env["USERPROFILE"] = str(home)
    if os.name == "nt":
        root = Path(env.get("SystemRoot", r"C:\Windows"))
        env["PATH"] = os.pathsep.join((str(root / "System32"), str(root)))
    else:
        env["PATH"] = "/usr/bin:/bin"
    return env


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def smoke(bin_dir, work, env, version):
    suffix = ".exe" if os.name == "nt" else ""
    raven, ravenc, rvm = (bin_dir / (name + suffix) for name in ("raven", "ravenc", "rvm"))
    banner = run([raven, "--version"], cwd=work, env=env)
    if not re.match(rf"^Raven {re.escape(version)}(?:\s|$)", banner):
        raise RuntimeError(f"Archive version mismatch: {banner!r}")
    source = work / "stdlib smoke.rvn"
    source.write_text('import "stdlib/math";\nimport "stdlib/crypto";\n'
                      'println(factorial(5));\nprintln(sha256_sum("abc"));\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env,
        expected="120\n" + hashlib.sha256(b"abc").hexdigest())
    renderer = work / "renderer info.rvn"
    renderer.write_text('let c=gfx_canvas(16,16);let i=gfx_renderer_info(c);println(i.window,i.available,i.accelerated);gfx_close(c);',encoding="utf-8")
    run([raven,"run",renderer],cwd=work,env=env,expected="false false false")
    accessibility = work / "accessible ui.rvn"
    accessibility.write_text('let t=gfx_ui_create(["column",0,0,0,0,0]);let f=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);'
                             'gfx_ui_widget(t,f,["text","value",true,false]);gfx_ui_placeholder(t,f,"Hint");gfx_ui_layout(t,100,20);'
                             'let a=gfx_ui_accessibility(t,false);println(a[0].role,a[0].label,a[0].text_value);gfx_ui_close(t);',encoding="utf-8")
    run([raven,"run",accessibility],cwd=work,env=env,expected="textfield Hint nil")
    png_source = work / "png smoke.rvn"
    png_source.write_text('let c=gfx_canvas(2,1);gfx_pixel_rgba(c,0,0,255,0,1,17);gfx_pixel_rgba(c,1,0,10,20,30,99);'
                          'println(gfx_save_png(c,"colors.png"));gfx_close(c);',encoding="utf-8")
    run([raven,"run",png_source],cwd=work,env=env,expected="true")
    png = (work/"colors.png").read_bytes()
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError("Invalid PNG signature")
    offset=8;compressed=b"";header=None
    while offset<len(png):
        n,kind=struct.unpack_from(">I4s",png,offset);end=offset+8+n
        data=png[offset+8:end];crc=struct.unpack_from(">I",png,end)[0]
        if zlib.crc32(kind+data)!=crc:raise RuntimeError("Invalid PNG CRC")
        if kind==b"IHDR":header=struct.unpack(">IIBBBBB",data)
        elif kind==b"IDAT":compressed+=data
        offset=end+4
    if header!=(2,1,8,6,0,0,0) or zlib.decompress(compressed)!=bytes([0,255,0,1,17,10,20,30,99]):
        raise RuntimeError("PNG export did not preserve exact RGBA")
    png_load = work / "png load smoke.rvn"
    png_load.write_text('if gfx_png_available(){let c=gfx_load_png("colors.png");println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,0));gfx_close(c);}else{println("optional codec unavailable");}',encoding="utf-8")
    decoded=run([raven,"run",png_load],cwd=work,env=env)
    if decoded not in ("optional codec unavailable","[255, 0, 1, 17] [10, 20, 30, 99]"):
        raise RuntimeError("PNG decoder did not preserve RGBA")
    source = work / "plain program.rvn"
    source.write_text('println(6 * 7);\n', encoding="utf-8")
    bytecode = work / "plain program.rvc"
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="42")
    standalone = work / ("standalone program" + suffix)
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    run([standalone], cwd=work, env=env, expected="42")
    # A separate AST fallback path should also work without the build tree.
    source.write_text('fn greet(name = "Raven") { return name; }\nprintln(greet());\n', encoding="utf-8")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    run([standalone], cwd=work, env=env, expected="Raven")


def text_test_environment(base):
    """Optional CI dependency staging, separate from the isolated baseline."""
    fixture = os.environ.get("RAVEN_TEST_FONT")
    shaping = os.environ.get("RAVEN_TEST_SHAPING") == "1"
    overrides = {
        "RAVEN_TEST_FREETYPE_LIBRARY": "RAVEN_FREETYPE_LIBRARY",
        "RAVEN_TEST_HARFBUZZ_LIBRARY": "RAVEN_HARFBUZZ_LIBRARY",
        "RAVEN_TEST_FRIBIDI_LIBRARY": "RAVEN_FRIBIDI_LIBRARY",
    }
    runtime_dir = os.environ.get("RAVEN_TEST_RUNTIME_DIR")
    if not fixture:
        if shaping or runtime_dir or any(os.environ.get(key) for key in overrides):
            raise RuntimeError("Optional text runtime tests require RAVEN_TEST_FONT")
        return None
    font = Path(fixture).resolve(strict=True)
    if not font.is_file():
        raise RuntimeError("RAVEN_TEST_FONT must identify a font file")
    result = dict(base, RAVEN_TEST_FONT=str(font))
    print(f"Text test fixture: {font} (SHA256 {sha256(font)})")
    if shaping:
        result["RAVEN_TEST_SHAPING"] = "1"
    for source, destination in overrides.items():
        if os.environ.get(source):
            runtime = Path(os.environ[source]).resolve(strict=True)
            if not runtime.is_file():
                raise RuntimeError(f"{source} must identify a runtime library file")
            result[destination] = str(runtime)
            print(f"Text test runtime {destination}: {runtime}")
    if runtime_dir:
        runtime = Path(runtime_dir).resolve(strict=True)
        if not runtime.is_dir():
            raise RuntimeError("RAVEN_TEST_RUNTIME_DIR must identify a directory")
        result["PATH"] = str(runtime) + os.pathsep + result["PATH"]
        print(f"Optional text-only runtime search directory: {runtime}")
    return result


def graphics_smoke(bin_dir, examples, work, env, text_env=None):
    """Exercise the packaged game/runtime APIs without a display or SDL2."""
    work.mkdir()
    suffix = ".exe" if os.name == "nt" else ""
    raven, ravenc, rvm = (bin_dir / (name + suffix) for name in ("raven", "ravenc", "rvm"))
    # Test the optional dependency's absence even on a developer machine with SDL2.
    env = dict(env, RAVEN_SDL2_LIBRARY=str(work / "nonexistent SDL2 library"))
    if text_env is not None:
        text_env = dict(text_env, RAVEN_SDL2_LIBRARY=env["RAVEN_SDL2_LIBRARY"])
    no_font = dict(env, RAVEN_FREETYPE_LIBRARY=str(work / "nonexistent FreeType library"))
    source = work / "graphics module.rvn"
    source.write_text('import "stdlib/graphics";\n'
                      'println(gfx_available());\n'
                      'println(gfx_gamepads_available());\n'
                      'println(gfx_font_available());\n'
                      'println(gfx_font_shaping_available());\n'
                      'let f=graphics_canvas(1,1);\n'
                      'graphics_clear(f,[1,2,3]);\n'
                      'println(gfx_get_pixel(f,0,0));\n'
                      'graphics_close(f);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=no_font, expected="false\nfalse\nfalse\nfalse\n[1, 2, 3]")
    source.write_text('import "stdlib/graphics";\nlet snapshot={pads:[[42,[-32768,32767,0,16384,32767,0],16385,1,16384]],overflow:false};\nlet pad=graphics_gamepad_find(snapshot,42);\nprintln(pad[0],graphics_gamepad_find(snapshot,99));\nprintln(graphics_gamepad_axis(pad,"left_x"),graphics_gamepad_axis(pad,"left_y"),graphics_gamepad_axis(pad,"right_x"),graphics_gamepad_axis(pad,"left_trigger"));\nprintln(graphics_gamepad_button(pad,"a"),graphics_gamepad_button(pad,"right","pressed"),graphics_gamepad_button(pad,"right","released"));\nlet source=gfx_canvas(2,1);graphics_clear_rgba(source,[250,40,20,128]);let dest=gfx_canvas(4,4);graphics_clear_rgba(dest,[0,0,0,0]);\ngraphics_draw_rotated_sprites(dest,source,[graphics_rotated_sprite([0,0,2,1],[1,1,2,1],90)]);\nprintln(gfx_get_pixel_rgba(dest,2,0));gfx_close(source);gfx_close(dest);\nlet tree=graphics_ui_grid_create(2,1,2);let child=graphics_ui_grid_add(tree,0,2,5,5,1);graphics_ui_add(tree,child,"leaf",1,1,1,0,0);graphics_ui_layout(tree,20,20);println(graphics_ui_rect(tree,child));gfx_ui_close(tree);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=no_font, expected='42 nil\n-1 1 0 1\ntrue false true\n[250, 40, 20, 128]\n[1, 1, 18, 18]')
    # Copy the archive's own source and external OBJ assets into a clean project.
    project = work / "graphics examples"
    shutil.copytree(examples, project / "examples" / "graphics")
    garden=project/"examples"/"graphics"/"raven_garden.rvn"
    garden_env=dict(env,RAVEN_GARDEN_SMOKE="1")
    run([raven,"run",garden],cwd=project,env=garden_env,expected="156 56 3 122 true")
    garden_image=(project/"raven-garden.png").read_bytes()
    garden_wire=project/"garden.rvc"
    run([ravenc,garden,"-o",garden_wire],cwd=project,env=garden_env)
    run([rvm,garden_wire],cwd=project,env=garden_env,expected="156 56 3 122 true")
    if (project/"raven-garden.png").read_bytes()!=garden_image:raise RuntimeError("Garden VM image differs")
    garden_app=project/("garden"+suffix)
    run([raven,"build",garden,"-o",garden_app],cwd=project,env=garden_env)
    run([garden_app],cwd=project,env=garden_env,expected="156 56 3 122 true")
    if (project/"raven-garden.png").read_bytes()!=garden_image:raise RuntimeError("Garden standalone image differs")

    focus=project/"examples"/"graphics"/"raven_focus.rvn"
    focus_file=project/"focus task data.focus"
    focus_env=dict(env,RAVEN_FOCUS_SMOKE="1",RAVEN_FOCUS_FILE=str(focus_file))
    focus_expected="3 2 666 true true\ntrue\n0"
    run([raven,"run",focus],cwd=project,env=focus_env,expected=focus_expected)
    focus_image=(project/"raven-focus.png").read_bytes()
    focus_model=focus_file.read_bytes()
    if focus_model!=b"RAVEN-FOCUS-1\n1\tPlan the day\n0\tBuild Raven\n1\tTake a break":raise RuntimeError("Focus save model differs")
    focus_app=project/("focus"+suffix)
    run([raven,"build",focus,"-o",focus_app],cwd=project,env=focus_env)
    run([focus_app],cwd=project,env=focus_env,expected=focus_expected)
    if (project/"raven-focus.png").read_bytes()!=focus_image or focus_file.read_bytes()!=focus_model:raise RuntimeError("Focus standalone image or model differs")

    source.write_text('import "stdlib/graphics";\nlet t=gfx_ui_create(["column",0,0,0,0,0]);let tabs=graphics_ui_tabs_create(t,["A","B"],0);println(graphics_ui_tabs_select(tabs,1),tabs.active,gfx_ui_shown(t,tabs.pages[0]),gfx_ui_shown(t,tabs.pages[1]));gfx_ui_close(t);\n',encoding="utf-8")
    run([raven,"run",source],cwd=work,env=no_font,expected="true 1 false true")
    source.write_text('import "stdlib/graphics";\nlet t=gfx_ui_create(["column",0,0,0,0,0]);let section=graphics_ui_disclosure_create(t,0,"Details",false);println(graphics_ui_disclosure_set(section,true),section.expanded,gfx_ui_shown(t,section.body));gfx_ui_close(t);\n',encoding="utf-8")
    run([raven,"run",source],cwd=work,env=no_font,expected="true true true")
    # Module-backed inline choice helper uses the packaged stdlib.
    # Older standalone launchers resolve imports relative to the project.
    shutil.copytree(examples.parent.parent / "stdlib", project / "stdlib")
    choice = project / "examples" / "graphics" / "ui_choice_preview.rvn"
    choice_expected = "High fidelity Hebrew false true true true"
    run([raven, "run", choice], cwd=project, env=no_font, expected=choice_expected)
    choice_image=(project/"raven-ui-choice.ppm").read_bytes()
    choice_header=b"P6\n640 390\n255\n"
    if not choice_image.startswith(choice_header) or len(choice_image)!=len(choice_header)+640*390*3:
        raise RuntimeError("Choice preview image is invalid")
    choice_app=project/("choice preview"+suffix)
    run([raven,"build",choice,"-o",choice_app],cwd=project,env=no_font)
    run([choice_app],cwd=project,env=no_font,expected=choice_expected)
    if (project/"raven-ui-choice.ppm").read_bytes()!=choice_image:
        raise RuntimeError("Choice preview standalone image differs")
    cases = (
        ("raven_fireflies", "raven-fireflies.ppm", 600, 360, "3 200 true\n0"),
        ("form_studio", "raven-form-studio.ppm", 540, 376, "5 0 5 5 true true true\n0"),
        ("ui_image_filter_preview", "raven-ui-image-filter.ppm", 752, 436, "2 true false true"),
        ("coordinate_lab4", "raven-coordinate-lab4.ppm", 784, 442, "true true\n0"),
        ("ray_cursor_studio", "raven-ray-studio.ppm", 780, 446, "true true true\n0 0"),
        ("texture_studio", "raven-texture-studio.ppm", 840, 500, "true nearest smooth true\n0 0"),
        ("smooth_batch_gallery", "raven-lighting-studio.ppm", 824, 474, "true true\n0"),
        ("raven_hypermatch", "raven-hypermatch.ppm", 760, 440, "3 1 true\n0"),
        ("rotated_atlas_preview", "raven-rotated-atlas.ppm", 620, 300, "[0, 0, 0, 0]\ntrue"),
        ("sprite_layers_preview", "raven-sprite-layers.ppm", 420, 220, "true\ntrue"),
        ("sprite_atlas_preview", "raven-sprite-atlas.ppm", 520, 240, "[0, 0, 0, 0] [76, 101, 236, 185]\ntrue"),
        ("render_demo", "raven-scene.ppm", 320, 180, "true"),
        ("orthographic_scene", "raven-orthographic.ppm", 640, 420, "true"),
        ("screen_to_world_preview", "raven-screen-to-world.ppm", 480, 320, "[0, 0, 2]\n[-3, 0, 4]\nnil\ntrue"),
        ("tesseract_section_preview", "raven-tesseract-section.ppm", 660, 300, "-1 6 8\n0 12 20\n1 6 8\ntrue"),
        ("four_dimensional_slice_preview", "raven-four-dimensional-slice.ppm", 480, 320, "16 [4, 0, 0] nil\n[3, 0, 0, 1]\ntrue"),
        ("lit_mesh4_preview", "raven-lit-mesh4.ppm", 720, 400, "16 48\ntrue"),
        ("lit_mesh_preview", "raven-lit-mesh.ppm", 720, 400, "12\ntrue"),
        ("primitive_gallery", "raven-primitive-gallery.ppm", 960, 704, "0\ntrue"),
        ("dense_mesh_culling_preview", "raven-dense-culling.ppm", 640, 360, "true true\ntrue\ntrue"),
        ("mesh_pick_preview", "raven-mesh-pick.ppm", 640, 400, "1 5\n[0, 0, 0]\ntrue\ntrue\ntrue\ntrue"),
        ("mesh_instances_preview", "raven-mesh-instances.ppm", 640, 420, "8 12\ntrue\n0"),
        ("retained_mesh_preview", "raven-retained-mesh.ppm", 640, 420, "8 12\ntrue\n0"),
        ("mesh4_instances_preview", "raven-mesh4-instances.ppm", 720, 400, "16 48 3\ntrue"),
        ("mesh4_pick_batch_preview", "raven-mesh4-pick-batch.ppm", 960, 464, "2 true 4 3 true\n0"),
        ("lit_instances_preview", "raven-lit-instances.ppm", 640, 420, "8 12\ntrue\n0"),
        ("mesh_pick_batch_preview", "raven-instance-pick.ppm", 640, 360, "2 true 3\ntrue"),
        ("wireframe_preview", "raven-wireframe.ppm", 720, 420, "12 48\ntrue"),
        ("lit4_instances_preview", "raven-lit4-instances.ppm", 720, 400, "16 48 3\ntrue"),
        ("retained_mesh4_preview", "raven-retained-mesh4.ppm", 640, 420, "16 48\ntrue\n0"),
        ("retained_texture_preview", "raven-retained-texture.ppm", 640, 420, "8 12 4 true\ntrue\n0"),
        ("tesseract4d_faces", "raven-tesseract-faces.ppm", 900, 470, "48\ntrue"),
        ("obj_textured", "raven-textured-obj.ppm", 800, 500, "12\ntrue"),
        ("physics_first_contact_preview", "raven-first-contact.ppm", 420, 220, "1 136 [-1, 0] true"),
        ("physics_broadphase_preview", "raven-broadphase.ppm", 460, 260, "[[0, 1], [4, 5], [7, 8]]\n[[0, 1]] []\ntrue"),
        ("physics_bounce", "raven-physics-bounce.ppm", 720, 440, "2\n0.5\n[0, 0, 0, -1]\ntrue"),
        ("sphere_collision_preview", "raven-sphere-collision.ppm", 480, 320, "376 208\n[-340, 0]\n0.5 [0, 0, 0, -1]\ntrue"),
        ("ui_disclosure_preview", "raven-disclosures.ppm", 560, 360, "true false true\ntrue false\n0 Raven Studio\ntrue\nRaven Studio 650\ntrue"),
        ("ui_tabs_preview", "raven-tabs.ppm", 640, 340, "true 1\nfalse true false\ntrue\ntrue\nRaven Studio true 680\ntrue"),
        ("ui_multi_damage_preview", "raven-ui-multi-damage.ppm", 400, 240, "24000 true"),
        ("ui_style_preview", "raven-ui-style.ppm", 420, 260, "4 true"),
        ("ui_wrapped_paragraph_preview", "raven-ui-wrapped-paragraph.ppm", 800, 450, "false true true"),
        ("ui_dashboard_update_preview", "raven-dashboard.ppm", 360, 206, "3 1 820 true true"),
        ("ui_responsive_transaction_preview", "raven-responsive-transaction.ppm", 460, 190, "2 true 750 true"),
        ("tilemap_preview", "raven-tilemap.ppm", 320, 200, "256 4800 true"),
        ("camera2_anchor_preview", "raven-camera2-anchor.ppm", 320, 220, "195 115 225 95 true"),
        ("world_tilemap_preview", "raven-world-tilemap.ppm", 320, 220, "true true"),
        ("world_sprite_preview", "raven-world-sprites.ppm", 320, 220, "12 true"),
        ("camera2_preview", "raven-camera2.ppm", 240, 160, "[80, 30] true"),
        ("animation_preview", "raven-animation.ppm", 280, 144, "3 0 true"),
        ("tilemap_query_preview", "raven-tilemap-query.ppm", 208, 144, "8 2 true"),
        ("ui_switch_preview", "raven-switch.ppm", 460, 240, "2 true false true\ntrue\nfalse\ntrue"),
        ("ui_spinbox_preview", "raven-spinbox.ppm", 540, 300, "17 3 20 2 650\ntrue\nfalse\ntrue"),
        ("ui_numeric_batch_preview", "raven-numeric-batch.ppm", 580, 300, "8\ntrue\n0\nfalse\n2\n100 870\ntrue\ntrue"),
        ("ui_child_alignment_preview", "raven-child-alignment.ppm", 620, 310, "[20, 68, 188, 30] [216, 80, 188, 38] [412, 101, 188, 30]\ntrue\n[412, 84, 188, 30]\ntrue"),
        ("ui_reorder_preview", "raven-reorder-toolbar.ppm", 640, 244, "true false\ntrue\n5 7\nPersistent text\ntrue"),
        ("ui_radio_preview", "raven-radio-settings.ppm", 520, 220, "false true true 1\ntrue false\n2\ntrue"),
        ("ui_grid_preview", "raven-grid-dashboard.ppm", 620, 270, "[14, 14, 190, 116] [415, 140, 191, 116]\ntrue false\ntrue"),
        ("ui_dashboard", "raven-ui-dashboard.ppm", 900, 540, "true\nfalse\n17\n1\n1\ntrue"),
        ("ui_controls_preview", "raven-ui-controls.ppm", 640, 360, "true\ntrue\nfalse\n7\ntrue"),
        ("ui_text_preview", "raven-ui-text.ppm", 480, 180, "Raven U!\ntrue\nfalse\ntrue"),
        ("ui_ordered_preview", "raven-ui-ordered.ppm", 480, 240, "First field\nSecond field\n3\ntrue\nfalse\ntrue"),
        ("ui_grapheme_preview", "raven-ui-grapheme.ppm", 480, 230, "AB\nAB\ntrue\nfalse\ntrue"),
        ("ui_range_preview", "raven-range.ppm", 480, 260, "990 640\ntrue\nfalse\ntrue"),
        ("ui_scroll_preview", "raven-scroll.ppm", 480, 260, "[0, 274]\ntrue\n[93, 274]\ntrue\ntrue"),
        ("ui_scrollbar_preview", "raven-scrollbar.ppm", 480, 260, "[0, 274]\n[101, 274]\ntrue\ntrue"),
        ("ui_reveal_preview", "raven-reveal.ppm", 480, 260, "[0, 274]\ntrue\n[160, 274]\ntrue\ntrue"),
        ("ui_focus_reveal_preview", "raven-focus-reveal.ppm", 480, 260, "[0, 274]\ntrue\n[160, 274]\ntrue\ntrue"),
        ("ui_resize_preview", "raven-resize.ppm", 480, 260, "true\n[480, 260]\n[80, 160, 190]\n[0, 0, 0]\ntrue\ntrue"),
        ("ui_alignment_preview", "raven-alignment.ppm", 480, 320, "true\nfalse\ntrue\ntrue"),
        ("ui_placeholder_preview", "raven-placeholder.ppm", 420, 240, "Raven 0\ntrue\nfalse\ntrue"),
        ("ui_programmatic_focus_preview", "raven-programmatic-focus.ppm", 420, 200, "true 4\nhello@example.org\ntrue false\ntrue"),
        ("ui_widget_state_preview", "raven-widget-state.ppm", 420, 250, "true Raven\ntrue true\ntrue false\ntrue false\ntrue"),
        ("ui_hidden_preview", "raven-hidden-panel.ppm", 420, 260, "true false\nLocal account true\n[12, 106, 396, 42]\ntrue false\ntrue"),
        ("ui_image_preview", "raven-image-widget.ppm", 480, 320, "true\ntrue false\ntrue false\ntrue"),
        ("ui_atlas_preview", "raven-atlas-ui.ppm", 480, 320, "4 2\ntrue false\ntrue"),
        ("ui_virtual_rows_preview", "raven-virtual-rows.ppm", 480, 300, "[15000005, 29999774]\n[500000, 500008]\n13 500000\ntrue false\ntrue"),
        ("ui_damage_preview", "raven-damage.ppm", 480, 180, "true\n1 33600\nfalse\ntrue"),
        ("ui_drag_preview", "raven-drag.ppm", 480, 180, "[0, 5]\ntrue\nfalse\ntrue\nCorvus graphics [6, 6]"),
        ("ui_selection_preview", "raven-selection.ppm", 480, 180, "[0, 14]\ntrue\nfalse\ntrue\nRaven desktop [13, 13]"),
        ("ui_pointer_caret_preview", "raven-pointer-caret.ppm", 480, 180, "abcXdef 4\ntrue\nfalse\ntrue"),
    )
    if text_env is not None:
        cases += (("font_preview", "raven-font-preview.ppm", 560, 340, "true\ntrue\nfalse\ntrue"),)
    fallback_images = []
    if text_env is not None and text_env.get("RAVEN_TEST_SHAPING") == "1":
        cases += (("ui_wrapped_paragraph_preview", "raven-ui-wrapped-paragraph.ppm", 800, 450, "true true true"),
                  ("bidi_preview", "raven-bidi-preview.ppm", 640, 360, "true\ntrue\nfalse\ntrue"),
                  ("ui_visual_caret_preview", "raven-visual-caret.ppm", 560, 230, "8 6 true\ntrue\nfalse\ntrue\n8"))
        shaping_probe = work / "shaping fallback.rvn"
        shaping_probe.write_text('println(gfx_font_available(),gfx_font_shaping_available());\n', encoding="utf-8")
        missing_shape = dict(text_env, RAVEN_HARFBUZZ_LIBRARY=str(work / "nonexistent shaping library"))
        run([raven, "run", shaping_probe], cwd=work, env=missing_shape, expected="true false")
        # Exercise the actual form with each optional runtime unavailable.
        # Only this text-test subprocess receives the explicitly staged DLL/dylib paths.
        missing_bidi = dict(text_env, RAVEN_FRIBIDI_LIBRARY=str(work / "nonexistent bidi library"))
        missing_font = dict(text_env, RAVEN_FREETYPE_LIBRARY=str(work / "nonexistent font library"))
        form = project / "examples" / "graphics" / "bidi_preview.rvn"
        image = project / "raven-bidi-preview.ppm"
        for fallback_env in (missing_shape, missing_bidi, missing_font):
            reference = None
            for mode in ("run", "--vm"):
                image.unlink(missing_ok=True)
                run([raven, mode, form], cwd=project, env=fallback_env, expected="false\ntrue\nfalse\ntrue")
                data = image.read_bytes()
                header = b"P6\n640 360\n255\n"
                if not data.startswith(header) or len(data) != len(header) + 640*360*3:
                    raise RuntimeError("Invalid optional shaping fallback image")
                pixels = data[len(header):]
                if pixels == pixels[:3] * (640 * 360):
                    raise RuntimeError("Optional shaping fallback rendered only a flat color")
                if reference is not None and data != reference:
                    raise RuntimeError("Fallback image differs across AST and VM")
                reference = data
            fallback_images.append(reference)
        if fallback_images[0] != fallback_images[1] or fallback_images[0] == fallback_images[2]:
            raise RuntimeError("Expected consistent basic-font fallback and distinct bitmap fallback")
        print("Shaping and font runtime absence: actual fallback images verified.")

    for name, filename, width, height, expected in cases:
        case_env = text_env if name in ("font_preview", "bidi_preview", "ui_visual_caret_preview") else env
        if name == "ui_wrapped_paragraph_preview":
            case_env = text_env if expected.startswith("true") else no_font
        if name == "raven_hypermatch":
            case_env = dict(env, RAVEN_HYPERMATCH_SMOKE="1")
        if name == "raven_fireflies":
            case_env = dict(env, RAVEN_FIREFLIES_SMOKE="1")
        source = project / "examples" / "graphics" / (name + ".rvn")
        bytecode = project / "example.rvc"
        standalone = project / ("game executable" + suffix)
        image = project / filename
        reference = None
        start_reference = None
        for mode in ("AST", "serialized VM", "standalone"):
            image.unlink(missing_ok=True)
            start_image=project/"raven-fireflies-start.ppm"
            if name=="raven_fireflies":start_image.unlink(missing_ok=True)
            if mode == "AST":
                command = [raven, "run", source]
            elif mode == "serialized VM":
                run([ravenc, source, "-o", bytecode], cwd=project, env=case_env)
                command = [rvm, bytecode]
            else:
                run([raven, "build", source, "-o", standalone], cwd=project, env=case_env)
                command = [standalone]
            run(command, cwd=project, env=case_env, expected=expected)
            data = image.read_bytes()
            header = f"P6\n{width} {height}\n255\n".encode("ascii")
            if name=="raven_fireflies":
                start_data=start_image.read_bytes()
                if not start_data.startswith(header) or len(start_data)!=len(header)+width*height*3 or start_data==data:
                    raise RuntimeError("Fireflies initial frame is missing, invalid or identical to completion")
                if start_reference is not None and start_data!=start_reference:
                    raise RuntimeError("Fireflies initial frame differs across routes")
                start_reference=start_data
            if not data.startswith(header) or len(data) != len(header) + width * height * 3:
                raise RuntimeError(f"{name} {mode}: invalid image dimensions or data")
            pixels = data[len(header):]
            if pixels == pixels[:3] * (width * height):
                raise RuntimeError(f"{name} {mode}: rendered only a flat color")
            if reference is not None and data != reference:
                raise RuntimeError(f"{name} {mode}: image differs from interpreter")
            reference = data
        if name == "bidi_preview" and reference in fallback_images:
            raise RuntimeError("Shaped output matches an unavailable-runtime fallback")
        print(f"Graphics example {name}: identical AST, serialized VM and standalone images.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--expected-version", default="")
    parser.add_argument("--include-editor", action="store_true")
    parser.add_argument("--crypto-license", type=Path, action="append", required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    build = args.build.resolve()
    output = args.out.resolve()
    output.mkdir(parents=True, exist_ok=True)
    os_name = {"Windows": "windows", "Darwin": "darwin", "Linux": "linux"}[platform.system()]
    arch = {"amd64": "x86_64", "x86_64": "x86_64", "arm64": "arm64", "aarch64": "arm64"}[
        platform.machine().lower()]
    suffix = ".exe" if os_name == "windows" else ""
    tools = [name + suffix for name in ("raven", "ravenc", "rvm", "rvndb")]
    candidates = (build / "Release", build)
    bin_source = next((p for p in candidates if all((p / tool).is_file() for tool in tools)), None)
    if bin_source is None:
        raise RuntimeError(f"All four Raven tools must be built in {build}")

    with tempfile.TemporaryDirectory(prefix="raven package verification ") as temporary:
        temp = Path(temporary)
        home, work = temp / "home", temp / "external project"
        home.mkdir()
        work.mkdir()
        env = isolated_env(home)
        text_env = text_test_environment(env)
        banner = run([bin_source / tools[0], "--version"], cwd=work, env=env)
        match = re.match(r"^Raven (\d+\.\d+\.\d+)(?:\s|$)", banner)
        if not match:
            raise RuntimeError(f"Cannot identify toolchain version: {banner!r}")
        version = match.group(1)
        if args.expected_version and args.expected_version.removeprefix("v") != version:
            raise RuntimeError(f"Release tag {args.expected_version!r} differs from binary version {version}")
        name = f"raven-v{version}-{os_name}-{arch}"
        package = temp / name
        bin_dir = package / "bin"
        bin_dir.mkdir(parents=True)
        for tool in tools:
            shutil.copy2(bin_source / tool, bin_dir / tool)
        shutil.copytree(root / "stdlib", package / "stdlib")
        shutil.copytree(root / "examples" / "graphics", package / "examples" / "graphics")
        (package / "docs").mkdir()
        for document in ("graphics.md", "physics.md", "ui.md"):
            shutil.copy2(root / "docs" / document, package / "docs" / document)
        for name_to_copy in ("README.md", "LICENSE", "install.sh", "install.ps1", "install.bat"):
            shutil.copy2(root / name_to_copy, package / name_to_copy)
        licenses = package / "licenses"
        licenses.mkdir()
        shutil.copy2(root / "licenses" / "UNICODE-LICENSE.txt", licenses / "UNICODE-LICENSE.txt")
        for index, license_file in enumerate(args.crypto_license, 1):
            shutil.copy2(license_file, licenses / f"OpenSSL-{index}-{license_file.name}.txt")
        editor = root / "editors" / "vscode"
        if args.include_editor:
            if not (editor / "out" / "extension.js").is_file():
                raise RuntimeError("Editor extension must be compiled before packaging")
            shutil.copytree(editor, package / "editors" / "vscode",
                            ignore=shutil.ignore_patterns("node_modules", "src", "*.vsix"))
            (package / "scripts").mkdir()
            for script in ("install_vscode_ext.sh", "install_vscode_ext.ps1"):
                shutil.copy2(root / "scripts" / script, package / "scripts" / script)

        # Build a real distribution archive, then smoke-test its extracted copy.
        if os_name == "windows":
            archive = output / (name + ".zip")
            with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                for file in sorted(package.rglob("*")):
                    if file.is_file():
                        zf.write(file, file.relative_to(temp))
        else:
            archive = output / (name + ".tar.gz")
            with tarfile.open(archive, "w:gz") as tf:
                tf.add(package, arcname=name)
        extracted = temp / "extracted"
        extracted.mkdir()
        shutil.unpack_archive(str(archive), str(extracted))
        extracted_bin = extracted / name / "bin"
        if os_name != "windows":
            inspector = ["otool", "-L"] if os_name == "darwin" else ["ldd"]
            for tool in tools:
                libraries = run([*inspector, extracted_bin / tool], cwd=work, env=env)
                if re.search(r"lib(?:ssl|crypto)\.(?:so|[0-9.]*dylib)", libraries):
                    raise RuntimeError(f"Unexpected shared OpenSSL dependency in {tool}: {libraries}")
                if os_name == "darwin" and ("/opt/homebrew/" in libraries or "/usr/local/Cellar/" in libraries):
                    raise RuntimeError(f"Package depends on the build machine's Homebrew libraries: {libraries}")
        smoke(extracted_bin, work, env, version)
        graphics_smoke(extracted_bin, extracted / name / "examples" / "graphics",
                       temp / "archive graphics", env, text_env)

        install_prefix = temp / "installed Raven"
        installer_env = dict(env, RAVEN_INSTALL_PREFIX=str(install_prefix),
                             RAVEN_NO_PATH_UPDATE="1",
                             RAVEN_NO_EDITOR="0" if args.include_editor else "1")
        if args.include_editor:
            (home / ".vscode" / "extensions").mkdir(parents=True)
        if os_name == "windows":
            powershell = shutil.which("pwsh") or str(Path(env["SystemRoot"]) / "System32" /
                                                      "WindowsPowerShell" / "v1.0" / "powershell.exe")
            run([powershell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                 extracted / name / "install.ps1"], cwd=work, env=installer_env)
        else:
            run(["/bin/bash", extracted / name / "install.sh"], cwd=work, env=installer_env)
        license_dir = install_prefix / "licenses" if os_name == "windows" else install_prefix / "share" / "raven" / "licenses"
        installed_unicode = license_dir / "UNICODE-LICENSE.txt"
        if not installed_unicode.is_file() or sha256(installed_unicode) != sha256(root / "licenses" / "UNICODE-LICENSE.txt"):
            raise RuntimeError("Installed Unicode data license is missing or changed")
        smoke(install_prefix / "bin", work, env, version)
        graphics_smoke(install_prefix / "bin", extracted / name / "examples" / "graphics",
                       temp / "installed graphics", env, text_env)
        if args.include_editor:
            installed_editor = home / ".vscode" / "extensions" / "raven-lang"
            for relative in ("package.json", "language-configuration.json", "out/extension.js"):
                actual = installed_editor / relative
                expected = extracted / name / "editors" / "vscode" / relative
                if not actual.is_file() or sha256(actual) != sha256(expected):
                    raise RuntimeError(f"Packaged editor extension was not installed correctly: {relative}")
            print("Packaged VS Code extension files installed in isolated editor home (activation not tested).")
        # No archive is accepted for a different version or if the program needs
        # build-tree paths. The platform's OS/CRT dependencies still apply.
        checksum = archive.with_name(archive.name + ".sha256")
        checksum.write_text(f"{sha256(archive)}  {archive.name}\n", encoding="ascii")
        print(f"Archive and isolated CLI smoke tests passed: {archive.name}")


if __name__ == "__main__":
    main()
