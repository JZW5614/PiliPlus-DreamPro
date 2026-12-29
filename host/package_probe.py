#!/usr/bin/env python3
"""Pinned r15 overlay and APK verification for the Dream Pro port."""
import argparse
from copy import deepcopy
from pathlib import Path
import re
import struct
import subprocess
from xml.etree import ElementTree as ET
from zipfile import ZipFile, ZIP_STORED

A = '{http://schemas.android.com/apk/res/android}'
MAIN = 'com.example.piliplus.MainActivity'
PLAYER = 'com.example.piliplus.vr.VrPlayerActivity'
MANIFEST = 'AndroidManifest.xml'
NATIVE = 'lib/arm64-v8a/libdreampro-browser.so'
DEX2 = 'classes2.dex'
AOT = 'lib/arm64-v8a/libapp.so'
ENGINE = 'lib/arm64-v8a/libflutter.so'
ENGINE_REV = b'89c39edfdfae2949f6806e4a315c0c08522238b7'
ASSET_PREFIX = 'assets/flutter_assets/'
REBUILT_ASSETS = {
    'NOTICES.Z',
    'assets/fonts/custom_icon.ttf',
    'fonts/MaterialIcons-Regular.otf',
    'packages/font_awesome_flutter/lib/fonts/fa-regular-400.ttf',
    'packages/font_awesome_flutter/lib/fonts/fa-solid-900.ttf',
    'packages/material_design_icons_flutter/lib/fonts/materialdesignicons-webfont.ttf',
}
AUDIO_SERVICE = Path('com/ryanheise/audioservice/AudioService.smali')
NOTIFICATION = 'public final f()Landroid/app/Notification;'
NOTIFICATION_ICON = '0x7f07009b'
MAIN_SMALI = Path('com/example/piliplus/MainActivity.smali')
STATE = Path('com/example/piliplus/vr/VrState.smali')
AUTO_ENTER_TASK = Path('com/example/piliplus/vr/VrState$1.smali')
QUICK_ENTER_LISTENER = Path('com/example/piliplus/vr/VrQuickChannel$1.smali')
PLAYER_SMALI = Path('com/example/piliplus/vr/VrPlayerActivity.smali')
HUD_SMALI = Path('com/example/piliplus/vr/VrHudRenderer.smali')
ROUTE = Path('com/example/piliplus/browserprobe/BrowserRoute.smali')
FLUTTER_JNI = Path('io/flutter/embedding/engine/FlutterJNI.smali')
VIEWPORT = Path('yq.smali')
HOST = 'Lcom/example/piliplus/browserprobe/BrowserProbe;'
HERE = Path(__file__).resolve().parent
VIEWPORT_SEND = ('    invoke-virtual/range {v6 .. v33}, Lio/flutter/embedding/engine/FlutterJNI;'
                 '->setViewportMetrics(FIIIIIIIIIIIIIII[I[I[IIIIIIIII)V')
PLAYER_CTOR = 'public constructor <init>()V'
PLAYER_INIT = 'private initXr()V'
PLAYER_DEPTH = 'private startZipDepthAsync()V'
PLAYER_TEARDOWN = 'private teardownXrOnly(Z)V'
PLAYER_CURTAIN_FREEZE = 'private startCurtainFreeze()V'
STATE_EXIT = 'public static onVrExited(Landroid/app/Activity;)V'
HUD_RENDER = 'public render(Ljava/lang/String;ZZZZZIIDDZILjava/util/List;IZIIIIZIZIII)Landroid/graphics/Bitmap;'
HUD_CLICK = 'public handleClick(FFLcom/example/piliplus/vr/VrPlayerActivity;ZLjava/util/List;)V'
CURTAIN_MS = 200  # Also the minimum accepted by the existing native curtain.
HUD_SCALE = 1.25
HUD_PIVOT = (512.0, 588.0)  # Keep the card's bottom edge above the separate status pill.


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def once(text, old, new):
    require(text.count(old) == 1, f'Unexpected anchor count: {old!r}')
    return text.replace(old, new, 1)


def scale_viewport(text):
    method = re.search(r'^\.method public final e\(\)V.*?^\.end method', text, re.M | re.S)
    require(method is not None, 'Missing pinned FlutterView viewport method')
    body = method.group()
    require('iget v7, v2, Loq;->a:F' in body and 'move/from16 v16, v3' in body,
            'Unexpected viewport DPR argument or register layout')
    require('iget v8, v2, Loq;->b:I' in body and 'iget v9, v2, Loq;->c:I' in body,
            'Unexpected physical size registers')
    for field, reg in (('d', 26), ('e', 27), ('f', 28), ('g', 29)):
        require(re.search(rf'iget v0, v2, Loq;->{field}:I\s+(?:\.line \d+\s+)*move/from16 v{reg}, v0', body),
                'Unexpected pinned FlutterJNI min/max width/height registers')
    # The JNI height and its separate layout limits must agree for the XR producer.
    # v3 is free after the old inset moved to v16. Keep the original flat constraints.
    patched = once(body, VIEWPORT_SEND, '    move-object/from16 v0, p0\n'
                   f'    invoke-static {{v0, v7, v8, v9}}, {HOST}->browserDensity(Landroid/view/View;FII)F\n'
                   '    move-result v7\n'
                   '    move v3, v9\n'
                   f'    invoke-static {{v0, v8, v9}}, {HOST}->browserHeight(Landroid/view/View;II)I\n'
                   '    move-result v9\n'
                   '    if-eq v3, v9, :dreampro_viewport_send\n'
                   '    move/from16 v28, v9\n'
                   '    move/from16 v29, v9\n'
                   '    :dreampro_viewport_send\n' + VIEWPORT_SEND)
    return text[:method.start()] + patched + text[method.end():]


def methods(text):
    return {m.group(1): m.group() for m in re.finditer(r'^\.method ([^\n]+)\n.*?^\.end method', text, re.M | re.S)}


def patch_method(text, signature, patch):
    body = methods(text)[signature]
    return once(text, body, patch(body))


def observe_pointer_mode(text):
    signature = 'public handlePlatformMessage(Ljava/lang/String;Ljava/nio/ByteBuffer;IJ)V'
    anchor = '    .locals 8\n'
    call = f'\n    invoke-static {{p1}}, {HOST}->updatePointerMode(Ljava/lang/String;)V\n'
    return patch_method(text, signature, lambda body: once(body, anchor, anchor + call))


def patch_flutter_jni(text):
    signature = 'public onSurfaceChanged(II)V'
    anchor = ('    invoke-direct {p0, v0, v1, p1, p2}, '
              'Lio/flutter/embedding/engine/FlutterJNI;->nativeSurfaceChanged(JII)V')
    resize = (f'    invoke-static {{p0, p1, p2}}, {HOST}->browserSurfaceHeight(Ljava/lang/Object;II)I\n'
              '    move-result p2\n\n')
    return patch_method(observe_pointer_mode(text), signature, lambda body: once(body, anchor, resize + anchor))


def patch_state(text):
    signature = 'public static enterVR(Landroid/app/Activity;)Z'
    original = methods(text)[signature]
    released = once(original, '.method ' + signature, '.method public static enterReleasedPlayer(Landroid/app/Activity;)Z')
    anchor = '    :cond_2\n    sget v3, Landroid/os/Build$VERSION;->SDK_INT:I'
    released = once(released, anchor, '    :cond_2\n'
                    f'    invoke-static {{v2}}, {HOST}->stampPlayerIntent(Landroid/content/Intent;)V\n\n'
                    + anchor.split('\n', 1)[1])
    gated = f''' .method {signature}
    .locals 1
    invoke-static {{p0}}, {HOST}->requestPlayer(Landroid/app/Activity;)Z
    move-result v0
    return v0
.end method
'''.lstrip()
    text = once(text, original, gated + '\n' + released)
    return patch_method(text, STATE_EXIT, patch_foreground_fallback)


def patch_foreground_fallback(body):
    # Leave finish(), mpv bookkeeping, and the original Intent untouched.
    pattern = (r'    sget-object p0, Lcom/example/piliplus/vr/VrState;->MAIN:Landroid/os/Handler;\n\n'
               r'(    new-instance v0, Lcom/example/piliplus/vr/VrState\$3;\n\n'
               r'    invoke-direct \{v0, v1\}, Lcom/example/piliplus/vr/VrState\$3;-><init>\(Landroid/app/Activity;\)V)\n\n'
               r'    const-wide/16 v1, 0x12c\n\n'
               r'    invoke-virtual \{p0, v0, v1, v2\}, Landroid/os/Handler;->postDelayed\(Ljava/lang/Runnable;J\)Z')
    match = re.search(pattern, body)
    require(match is not None, 'Missing pinned Flutter foreground fallback')
    return once(body, match.group(), match.group(1) + '\n\n'
                f'    invoke-static {{v1, v0}}, {HOST}->postFlutterForegroundFallback(Landroid/app/Activity;Ljava/lang/Runnable;)V')


def stay_in_flutter_cinema(text):
    # The stock timer only fired after the Flutter player was set up. Let that
    # player keep its existing video Surface; the normal fullscreen action
    # changes the widget layout, not the XR session. Explicit VR is separate.
    signature = 'public run()V'
    original = methods(text)[signature]
    reset = ('    invoke-static {v0}, Lcom/example/piliplus/vr/VrState;'
             '->-$$Nest$sfputautoEnterScheduled(Z)V')
    launch = '    invoke-static {v0}, Lcom/example/piliplus/vr/VrState;->enterVR(Landroid/app/Activity;)Z'
    require(original.count(reset) == 1 and original.count(launch) == 1,
            'Unexpected native cinema timer')
    return once(text, original, f'''.method {signature}
    .locals 2

    const/4 v0, 0x0
{reset}

    const-string v0, "DreamProCinema"
    const-string v1, "Keeping video in the browser XR session; skipping automatic native cinema"
    invoke-static {{v0, v1}}, Landroid/util/Log;->i(Ljava/lang/String;Ljava/lang/String;)I
    return-void
.end method''')


def patch_curtain(text):
    for name, old in (('CACHED', 1000), ('COLD', 3600)):
        field = f'.field private static final CURTAIN_MS_{name}:J = '
        text = once(text, field + f'{old:#x}L', field + f'{CURTAIN_MS:#x}L')
    # The Java pause and native animation both use these inlined values.
    for signature, reg, old_values in (
        (PLAYER_CTOR, 'v5', (3600,)),
        (PLAYER_INIT, 'v5', (1000, 3600)),
        (PLAYER_DEPTH, 'v3', (1000, 3600)),
    ):
        body = methods(text)[signature]
        patched = body
        for old in old_values:
            patched = once(patched, f'const-wide/16 {reg}, {old:#x}', f'const-wide/16 {reg}, {CURTAIN_MS:#x}')
        text = once(text, body, patched)
    return text


def patch_notification(text):
    # A repackaged application id can miss a named lookup in the pinned
    # resource table. Keep custom icons when found, fallback only when absent.
    put = '    iput v8, v7, Landroid/app/Notification;->icon:I'
    return patch_method(text, NOTIFICATION, lambda body: once(body, put, f'''    if-nez v8, :dreampro_icon_ready
    const v8, {NOTIFICATION_ICON}

    :dreampro_icon_ready
{put}'''))


def patch_player(text):
    text = patch_curtain(text)
    # Stop new frame callbacks before releasing the texture, and reject any
    # callback already dispatched to the main Handler after XR has stopped.
    player = 'Lcom/example/piliplus/vr/VrPlayerActivity;'
    teardown_guard = f'''
    iget-object v0, p0, {player}->vrTexture:Landroid/graphics/SurfaceTexture;
    if-eqz v0, :dreampro_frame_listener_cleared
    const/4 v1, 0x0
    invoke-virtual {{v0, v1}}, Landroid/graphics/SurfaceTexture;->setOnFrameAvailableListener(Landroid/graphics/SurfaceTexture$OnFrameAvailableListener;)V

    :dreampro_frame_listener_cleared
'''
    freeze_guard = f'''
    iget-boolean v0, p0, {player}->exited:Z
    if-nez v0, :dreampro_skip_curtain
    iget-boolean v0, p0, {player}->isRunning:Z
    if-nez v0, :dreampro_start_curtain

    :dreampro_skip_curtain
    return-void

    :dreampro_start_curtain
'''
    text = patch_method(text, PLAYER_TEARDOWN, lambda body: once(body, '    .locals 6\n',
                                                                '    .locals 6\n' + teardown_guard))
    text = patch_method(text, PLAYER_CURTAIN_FREEZE, lambda body: once(body, '    .locals 9\n',
                                                                      '    .locals 9\n' + freeze_guard))
    create = '    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V'
    body = methods(text)['protected onCreate(Landroid/os/Bundle;)V']
    gated = once(body, create + '\n\n', '')
    gated = once(gated, '    .locals 11\n', f'''    .locals 11

{create}
    invoke-static {{p0}}, {HOST}->claimPlayer(Landroid/app/Activity;)Z
    move-result v0
    if-nez v0, :dreampro_claimed
    const/4 v0, 0x1
    iput-boolean v0, p0, Lcom/example/piliplus/vr/VrPlayerActivity;->exited:Z
    invoke-virtual {{p0}}, Landroid/app/Activity;->finish()V
    return-void

    :dreampro_claimed
''')
    text = once(text, body, gated)
    anchor = '    :try_start_0\n    new-instance v0, Lio/github/gblandro/p5m/XrBridge;'
    text = once(text, anchor, f'''    invoke-static {{p0}}, {HOST}->beginPlayerXr(Landroid/app/Activity;)Z
    move-result v0
    if-nez v0, :dreampro_player_allowed
    invoke-virtual {{p0}}, Landroid/app/Activity;->finish()V
    return-void

    :dreampro_player_allowed
''' + anchor)
    anchor = '    invoke-virtual {p1}, Lio/github/gblandro/p5m/XrBridge;->destroy()V'
    text = once(text, anchor, anchor + f'\n    invoke-static {{p0}}, {HOST}->endPlayerXr(Landroid/app/Activity;)V')
    anchor = '    invoke-super {p0}, Landroid/app/Activity;->onDestroy()V'
    return once(text, anchor, anchor + f'\n    invoke-static {{p0}}, {HOST}->playerDestroyed(Landroid/app/Activity;)V')


def patch_hud(text):
    # Scale the existing quad's drawn controls and map clicks back to the
    # original rectangles. Native ray/alpha hit testing still sees the bitmap.
    def constant(reg, value):
        bits, = struct.unpack('>I', struct.pack('>f', value))
        return f'    const/high16 {reg}, {bits:#x}' if not bits & 0xffff else f'    const {reg}, {bits:#x}'

    x, y = HUD_PIVOT
    scale = '\n'.join((
        '    invoke-virtual {v1}, Landroid/graphics/Canvas;->save()I',
        constant('v2', HUD_SCALE), '    move v3, v2', constant('v4', x), constant('v5', y),
        '    invoke-virtual {v1, v2, v3, v4, v5}, Landroid/graphics/Canvas;->scale(FFFF)V',
    ))
    clear = '    invoke-virtual {v1, v3, v2}, Landroid/graphics/Canvas;->drawColor(ILandroid/graphics/PorterDuff$Mode;)V'
    pill = ('    invoke-direct {p0, v1}, '
            'Lcom/example/piliplus/vr/VrHudRenderer;->drawBottomStatusPill(Landroid/graphics/Canvas;)V')
    text = patch_method(text, HUD_RENDER, lambda body: once(
        once(body, clear, clear + '\n\n' + scale), pill,
        '    invoke-virtual {v1}, Landroid/graphics/Canvas;->restore()V\n\n' + pill))

    inverse = '\n'.join((
        constant('v0', HUD_SCALE),
        constant('p4', x), '    sub-float/2addr p1, p4', '    div-float/2addr p1, v0', '    add-float/2addr p1, p4',
        constant('p4', y), '    sub-float/2addr p2, p4', '    div-float/2addr p2, v0', '    add-float/2addr p2, p4',
    ))
    coord = '    mul-float/2addr p2, p4'
    return patch_method(text, HUD_CLICK, lambda body: once(body, coord, coord + '\n\n' + inverse))


def prepare(stock, r15, project):
    engine = 'io/flutter/embedding/engine/'
    for name, markers in {
        'v8.smali': ('Lqq;', 'Lsq;', 'Lyq;'),
        'qq.smali': ('Landroid/view/SurfaceView;', 'getAttachedRenderer()', '->onSurfaceWindowChanged('),
        'sq.smali': ('Landroid/view/TextureView;', 'getAttachedRenderer()', '->onSurfaceWindowChanged('),
        'pq.smali': ('->onSurfaceChanged(II)V', '->j()V'),
        'yq.smali': ('h:Lqq;', 'i:Lsq;'),
        engine + 'renderer/e.smali': ('a:Lio/flutter/embedding/engine/FlutterJNI;', 'c:Landroid/view/Surface;',
                                      '.field public d:Z', '->onSurfaceDestroyed()V'),
        engine + 'FlutterJNI.smali': ('public isAttached()Z', 'public scheduleFrame()V', 'nativeSurfaceWindowChanged(',
                                      'ensureRunningOnMainThread()V'),
        'v3.smali': ('->getAxisValue(II)F', '->dispatchPointerDataPacket(Ljava/nio/ByteBuffer;I)V'),
    }.items():
        actual = (stock / name).read_bytes()
        require(actual == (r15 / name).read_bytes(), f'Flutter glue differs from stock DEX: {name}')
        require(all(marker.encode() in actual for marker in markers), f'Unknown Flutter glue: {name}')
    flutter_view = (stock / VIEWPORT).read_text(encoding='utf-8')
    touch = re.search(r'^\.method public final onTouchEvent\(Landroid/view/MotionEvent;\)Z.*?^\.end method',
                      flutter_view, re.M | re.S)
    require(touch is not None and 'Lv3;->d(Landroid/view/MotionEvent;Landroid/graphics/Matrix;)V' in touch.group(),
            'Unknown Flutter touch route')
    generic = re.search(r'^\.method public final onGenericMotionEvent\(Landroid/view/MotionEvent;\)Z.*?^\.end method',
                        flutter_view, re.M | re.S)
    require(generic is not None and all(marker in generic.group() for marker in (
        '->isFromSource(I)Z', '0x8', 'Lv3;->a(Landroid/view/MotionEvent;', '->dispatchPointerDataPacket(')),
        'Unknown Flutter wheel route')
    require('.super Lv8;' in (stock / MAIN_SMALI).read_text(encoding='utf-8'), 'Unexpected stock MainActivity')
    print('Pinned stock DEX: MainActivity -> v8 -> yq / qq / sq; target renderer=e.c, FlutterJNI=e.a')

    tree = ET.parse(HERE / 'r15-manifest.xml')
    app = tree.getroot().find('application')
    main = app.find(f"activity[@{A}name='{MAIN}']")
    player = app.find(f"activity[@{A}name='{PLAYER}']")
    require(app.find(f"meta-data[@{A}name='qiyu-sdk-flag']").get(A + 'value') == 'true',
            'Expected r15 VR classification flag')
    entry = player.find('intent-filter')
    focus = player.find(f"meta-data[@{A}name='com.oculus.vr.focusaware']")
    require(entry is not None and focus is not None and entry.find(
        f"category[@{A}name='android.intent.category.LAUNCHER']") is not None, 'Expected r15 launcher')
    player.remove(entry)
    player.set(A + 'exported', 'false')
    main.append(entry)
    main.append(deepcopy(focus))
    ET.register_namespace('android', A[1:-1])
    tree.write(project / MANIFEST, encoding='utf-8', xml_declaration=True)

    smali = project / 'smali'
    flutter_jni = smali / FLUTTER_JNI
    flutter_jni.write_text(patch_flutter_jni(flutter_jni.read_text(encoding='utf-8')), encoding='utf-8', newline='\n')
    viewport = smali / VIEWPORT
    viewport.write_text(scale_viewport(viewport.read_text(encoding='utf-8')), encoding='utf-8', newline='\n')
    print('Pinned yq.e -> FlutterJNI.setViewportMetrics: adjust browser DPR, atlas height and min/max layout height')
    path = smali / MAIN_SMALI
    text = path.read_text(encoding='utf-8')
    install = '    invoke-static {p0}, Lcom/example/piliplus/vr/VrModeButton;->install(Landroid/app/Activity;)V'
    require(text.count(install) == 2, 'Expected r15 native VR entry button')
    start = text.index('.method public onResume()V')
    settings = ('    invoke-static {p0}, Lcom/example/piliplus/vr/VrState;->loadAutoEnter(Landroid/content/Context;)V\n'
                '    invoke-static {p0}, Lcom/example/piliplus/vr/VrQuickChannel;->register(Landroid/app/Activity;)V\n')
    text = once(text[:start], install, f'    invoke-static {{p0}}, {HOST}->coverFlatContent(Landroid/app/Activity;)V\n'
                + settings.rstrip()) + once(text[start:], install, f'    invoke-static {{p0}}, {HOST}->resume(Landroid/app/Activity;)V')
    pause = f''' .method public onPause()V
    .locals 0
    invoke-static {{p0}}, {HOST}->pause(Landroid/app/Activity;)V
    invoke-super {{p0}}, Lv8;->onPause()V
    return-void
.end method

.method public onDestroy()V
    .locals 0
    invoke-static {{p0}}, {HOST}->pause(Landroid/app/Activity;)V
    invoke-super {{p0}}, Lv8;->onDestroy()V
    return-void
.end method
'''.lstrip()
    require('onPause()V' not in text and 'onDestroy()V' not in text, 'Unexpected lifecycle override')
    path.write_text(text + '\n' + pause, encoding='utf-8', newline='\n')
    for name, patch in ((STATE, patch_state), (AUTO_ENTER_TASK, stay_in_flutter_cinema),
                        (AUDIO_SERVICE, patch_notification),
                        (PLAYER_SMALI, patch_player), (HUD_SMALI, patch_hud)):
        path = smali / name
        path.write_text(patch(path.read_text(encoding='utf-8')), encoding='utf-8', newline='\n')
    path = smali / ROUTE
    path.parent.mkdir(parents=True, exist_ok=False)
    path.write_bytes((HERE / 'BrowserRoute.smali').read_bytes())


def entries(z):
    names = z.namelist()
    require(len(set(names)) == len(names), 'Duplicate ZIP entry')
    return {n for n in names if not re.fullmatch(r'META-INF/(?:MANIFEST\.MF|[^/]+\.(?:RSA|DSA|EC|SF))', n, re.I)}


def run(*cmd):
    return subprocess.check_output([str(x) for x in cmd], encoding='utf-8', errors='replace')


def tree(aapt, apk):
    return run(aapt, 'dump', 'xmltree', apk, MANIFEST)


def check_resources(aapt, base, compiled):
    def names(apk):
        return dict(re.findall(r'\bspec resource (0x7f[0-9a-f]{6})\s+[^:\s]+:([^\s:]+):',
                               run(aapt, 'dump', 'resources', apk)))
    before, after = names(base), names(compiled)
    refs = set(re.findall(r'=@(0x7f[0-9a-f]{6})\b', tree(aapt, compiled)))
    require(refs and all(ref in before and before[ref] == after.get(ref) for ref in refs), 'Manifest resource mapping drift')
    require(before.get(NOTIFICATION_ICON) == 'drawable/ic_notification_icon', 'Pinned notification icon missing')
    print(f'{len(refs)} manifest resource IDs match the r15 resource table')


def snapshot_versions(data):
    return re.findall(rb'\xf5\xf5\xdc\xdc.{16}([0-9a-f]{32})', data, re.S)


def flutter_payload(base_zip, aot_file=None, *, apk_only_assets=()):
    if aot_file is None:
        return {}
    data = aot_file.read_bytes()
    original = base_zip.read(AOT)
    require(data[:6] == b'\x7fELF\x02\x01' and data[18:20] == b'\xb7\x00', 'Flutter AOT is not ARM64 ELF')
    require(ENGINE_REV in base_zip.read(ENGINE), 'Pinned Flutter engine mismatch')
    require(snapshot_versions(data) == snapshot_versions(original) and snapshot_versions(data),
            'Incompatible Dart snapshot version')
    require(data != original and all(s.encode('utf-16le') in data for s in ('返回选片', '原生全景与立体')),
            'Dream Pro cinema UI missing from AOT')
    root = aot_file.parent.parent / 'flutter_assets'
    source = {path.relative_to(root).as_posix(): path for path in root.rglob('*') if path.is_file()}
    stock = {name.removeprefix(ASSET_PREFIX) for name in entries(base_zip) if name.startswith(ASSET_PREFIX)}
    apk_only_assets = set(apk_only_assets)
    require(apk_only_assets <= stock and not (source.keys() & apk_only_assets) and
            source.keys() == stock - apk_only_assets, 'Flutter asset set differs from the fixed release')
    payload = {AOT: data}
    for name, path in source.items():
        key = ASSET_PREFIX + name
        rebuilt = path.read_bytes()
        if rebuilt != base_zip.read(key):
            require(name in REBUILT_ASSETS, f'Unexpected Flutter asset payload: {name}')
            payload[key] = rebuilt
    return payload


def pack(base, compiled, lib, dex, output, aapt, aot_file=None):
    check_resources(aapt, base, compiled)
    with ZipFile(base) as a, ZipFile(compiled) as b, ZipFile(output, 'x') as c:
        keys = entries(a)
        payload = flutter_payload(a, aot_file)
        require(not {NATIVE, DEX2}.intersection(keys), 'Probe entries collide with baseline')
        for item in a.infolist():
            name = item.filename
            if name in keys:
                c.writestr(item, payload[name] if name in payload else
                           (b if name in {MANIFEST, 'classes.dex'} else a).read(name))
        c.write(lib, NATIVE, compress_type=ZIP_STORED)
        c.write(dex, DEX2, compress_type=ZIP_STORED)


def verify(base, output, aapt, llvm, new_library, aot_file=None):
    with ZipFile(base) as a, ZipFile(output) as b:
        require(b.testzip() is None, 'Bad APK ZIP CRC')
        keys = entries(a)
        require(entries(b) == keys | {NATIVE, DEX2}, 'Unexpected APK entries')
        changed = {name for name in keys if a.read(name) != b.read(name)}
        payload = flutter_payload(a, aot_file)
        require(changed == {MANIFEST, 'classes.dex'} | payload.keys(), f'Unexpected changed APK entries: {changed}')
        require(all(b.read(name) == data for name, data in payload.items()), 'Packaged Flutter payload mismatch')
        require(b.read(NATIVE) == new_library.read_bytes(), 'Library differs from compiled binary')
        require(b.read(DEX2).startswith(b'dex\n'), 'Second DEX missing/invalid')
        print(f'{len(keys - changed)} unchanged r15 APK entries, including the original Flutter engine')
        print(f'Changed: {sorted(changed)}; added: {[DEX2, NATIVE]}')

    badging = run(aapt, 'dump', 'badging', output)
    require(re.search(r'\bspec resource ' + NOTIFICATION_ICON + r'\s+com\.example\.piliplus:drawable/ic_notification_icon:',
                      run(aapt, 'dump', 'resources', output)), 'Final APK missing notification fallback resource')
    require(re.findall(r"^launchable-activity: name='([^']+)'", badging, re.M) == [MAIN], 'Wrong launcher')
    require(re.search(r"^package: name='com\.example\.piliplus\.dreampro' versionCode='5590' "
                      r"versionName='2\.2\.0-979b06418'", badging, re.M), 'Wrong app id or version')
    require("native-code: 'arm64-v8a'" in badging, 'Unexpected ABI')
    xml = tree(aapt, output)
    activities = re.findall(r"^      E: activity\b.*?(?=^      E: |\Z)", xml, re.M | re.S)
    player = [node for node in activities if f'="{PLAYER}"' in node]
    require(len(player) == 1 and 'android:enabled(0x0101000e)=(type 0x12)0x0' not in player[0]
            and 'android:exported(0x01010010)=(type 0x12)0x0' in player[0]
            and 'android:process' not in player[0] and 'android:process' not in xml.split('E: application', 1)[1].split('E:', 1)[0]
            and 'com.oculus.vr.focusaware' in player[0] and 'E: intent-filter' not in player[0], 'Player launch barrier missing')
    require(re.search(r'android:name[^\n]*"qiyu-sdk-flag"[^\n]*\n\s*A: android:value[^\n]*\(type 0x12\)0xffffffff', xml),
            'Qiyu classification no longer boolean true')
    print(f'Only launcher: {MAIN}; player enabled, internal, same process and no intent filter; Qiyu flag true')

    elf = run(llvm / 'llvm-readelf.exe', '-h', '-d', new_library)
    require(re.search(r'Machine:\s+AArch64', elf), 'Probe ELF is not AArch64')
    deps = set(re.findall(r'\(NEEDED\).*?\[([^\]]+)\]', elf))
    require({'libopenxr_loader.so', 'libEGL.so', 'libGLESv3.so'} <= deps <= {
        'libopenxr_loader.so', 'libEGL.so', 'libGLESv3.so', 'liblog.so', 'libc.so', 'libm.so', 'libdl.so'},
        f'Unexpected probe dependencies: {deps}')
    nm = run(llvm / 'llvm-nm.exe', '-D', '--defined-only', new_library)
    require(re.findall(r'\bJava_\w+', nm) == ['Java_com_example_piliplus_browserprobe_BrowserProbe_nativeRun'],
            'Unexpected JNI exports')
    print(f'Probe AArch64; standalone JNI; dependencies: {sorted(deps)}')


def verify_dex(base, output, secondary):
    old = {p.relative_to(base): p for p in base.rglob('*.smali')}
    new = {p.relative_to(output): p for p in output.rglob('*.smali')}
    require(new.keys() - old.keys() == {ROUTE} and not old.keys() - new.keys(), 'Unexpected class additions/removals')
    changed = {p for p in old if old[p].read_bytes() != new[p].read_bytes()}
    require(changed == {MAIN_SMALI, STATE, AUTO_ENTER_TASK, VIEWPORT, PLAYER_SMALI, HUD_SMALI, AUDIO_SERVICE, FLUTTER_JNI},
            f'Unexpected disassembled class changes: {changed}')
    def without_debug_lines(text):
        return [line.strip() for line in text.splitlines() if line.strip() and not line.lstrip().startswith('.line ')]
    reference = methods(patch_notification(old[AUDIO_SERVICE].read_text(encoding='utf-8')))
    packaged = methods(new[AUDIO_SERVICE].read_text(encoding='utf-8'))
    # Disassembly canonicalizes labels, including the new fallback branch.
    def instructions(body):
        return [re.sub(r':(?:dreampro_icon_ready|cond_[0-9a-f]+)\b', ':branch', line)
                for line in without_debug_lines(body)]
    require(reference.keys() == packaged.keys() and all(instructions(reference[k]) == instructions(packaged[k])
            for k in reference), 'AudioService differs from the targeted notification fallback')
    print('AudioService: fallback small icon verified in final DEX and resource table')
    actual_timer = new[AUTO_ENTER_TASK].read_text(encoding='utf-8')
    expected_timer = stay_in_flutter_cinema(old[AUTO_ENTER_TASK].read_text(encoding='utf-8'))
    require(without_debug_lines(actual_timer) == without_debug_lines(expected_timer),
            'Native timer must only clear its queued flag and keep Flutter playback in the current session')
    enter_call = 'Lcom/example/piliplus/vr/VrState;->enterVR(Landroid/app/Activity;)Z'
    callers = {p for p in new if p.suffix == '.smali' and p.parts[:4] == STATE.parts[:4]
               and enter_call in new[p].read_text(encoding='utf-8')}
    require(callers == {QUICK_ENTER_LISTENER}
            and old[QUICK_ENTER_LISTENER].read_bytes() == new[QUICK_ENTER_LISTENER].read_bytes(),
            'Only the unchanged explicit VR quick button may request the legacy cinema')
    original_viewport = old[VIEWPORT].read_text(encoding='utf-8')
    patched_viewport = new[VIEWPORT].read_text(encoding='utf-8')
    def viewport_instructions(text):
        # Baksmali renumbers the conditional targets after adding the flat-path branch.
        labels = {}
        def normalize(match):
            return labels.setdefault(match[0], f':viewport_target_{len(labels)}')
        body = methods(text)['public final e()V']
        canonical = re.sub(r':(?:dreampro_viewport_send|cond_[0-9a-f]+)\b', normalize, body)
        return without_debug_lines(once(text, body, canonical))
    require(viewport_instructions(patched_viewport) == viewport_instructions(scale_viewport(original_viewport)),
            'Unexpected instruction changes in FlutterView')
    print('FlutterView final DEX: XR height and both layout limits agree; the flat path keeps its original limits')
    require(without_debug_lines(new[FLUTTER_JNI].read_text(encoding='utf-8')) ==
            without_debug_lines(patch_flutter_jni(old[FLUTTER_JNI].read_text(encoding='utf-8'))),
            'Unexpected instruction changes in FlutterJNI')
    route = new[ROUTE].read_text(encoding='utf-8')
    require('refreshViewport(Landroid/view/View;)V' in route and 'invoke-virtual {p0}, Lyq;->e()V' in route,
            'Missing viewport redispatch route')
    require('sendCinemaWake(Ljava/lang/Object;)V' in route and '"dreampro/cinema_pointer/wake"' in route and
            '->dispatchEmptyPlatformMessage(Ljava/lang/String;I)V' in route, 'Missing cinema trigger wake route')
    require(len(re.findall(r'BrowserProbe;->pause\(Landroid/app/Activity;\)V', new[MAIN_SMALI].read_text(encoding='utf-8'))) == 2,
            'Missing browser cleanup lifecycle calls')
    main_text = new[MAIN_SMALI].read_text(encoding='utf-8')
    flutter_activity = new[Path('v8.smali')].read_text(encoding='utf-8')
    back = re.search(r'^\.method public onBackPressed\(\)V.*?^\.end method', flutter_activity, re.M | re.S)
    require('.super Lv8;' in main_text and ' onBackPressed()V' not in main_text
            and back is not None and '"popRoute"' in back.group(), 'Unexpected Flutter back route')
    cover_call = f'{HOST}->coverFlatContent(Landroid/app/Activity;)V'
    on_create = re.search(r'^\.method public onCreate.*?^\.end method', main_text, re.M | re.S).group()
    require(main_text.count(cover_call) == 1 and cover_call in on_create, 'Missing startup cover onCreate hook')
    require(on_create.index('->loadAutoEnter(') < on_create.index('Lcom/example/piliplus/vr/VrQuickChannel;->register(')
            and 'Lcom/example/piliplus/vr/VrModeButton;->install(' not in main_text,
            'Flutter quick/auto entry must be restored without the native button overlay')
    targets = [p for p in new if p.name.startswith(('VrState', 'VrPlayerActivity', 'VrQuickChannel'))]
    player_class_ref = re.compile(r'^\s*const-class\s+\S+, Lcom/example/piliplus/vr/VrPlayerActivity;', re.M)
    require([p for p in targets if player_class_ref.search(new[p].read_text(encoding='utf-8'))] == [STATE],
            'Unexpected explicit launch source for player Activity')
    route_state = new[STATE].read_text(encoding='utf-8')
    state_before, state_after = methods(old[STATE].read_text(encoding='utf-8')), methods(route_state)
    gate_name = 'public static enterVR(Landroid/app/Activity;)Z'
    released_name = 'public static enterReleasedPlayer(Landroid/app/Activity;)Z'
    require(state_after.keys() - state_before.keys() == {released_name} and not state_before.keys() - state_after.keys()
            and all(state_before[k] == state_after[k] for k in state_before if k not in (gate_name, STATE_EXIT)),
            'Other VrState methods changed')
    require(without_debug_lines(state_after[STATE_EXIT]) == without_debug_lines(patch_foreground_fallback(state_before[STATE_EXIT])),
            'Foreground fallback patch changed original exit bookkeeping')
    gate, launch = state_after[gate_name], state_after[released_name]
    require(f'{HOST}->requestPlayer(Landroid/app/Activity;)Z' in gate and 'startActivity' not in gate
            and launch.index('->stampPlayerIntent(') < launch.index('->startActivity(')
            and '->setLaunchDisplayId(I)' in launch and '->videoSize()' in launch, 'Unsafe player routing')
    pb = methods(old[PLAYER_SMALI].read_text(encoding='utf-8'))
    pa = methods(new[PLAYER_SMALI].read_text(encoding='utf-8'))
    require(pb.keys() == pa.keys(), 'Player methods added or removed')
    expected_player = {
        'protected onCreate(Landroid/os/Bundle;)V': ('->claimPlayer(', '->vrActive:Z'),
        'private initXr()V': ('->beginPlayerXr(', 'Lio/github/gblandro/p5m/XrBridge;->create()Z'),
        PLAYER_TEARDOWN: ('Lio/github/gblandro/p5m/XrBridge;->destroy()V', '->endPlayerXr('),
        'protected onDestroy()V': ('->teardownXrOnly(Z)V', '->playerDestroyed('),
    }
    require({k for k in pb if pb[k] != pa[k]} == expected_player.keys() | {PLAYER_CTOR, PLAYER_DEPTH, PLAYER_CURTAIN_FREEZE},
            'Unexpected player method changes')
    curtain_patch = methods(patch_curtain(old[PLAYER_SMALI].read_text(encoding='utf-8')))
    require(all(pa[k] == curtain_patch[k] for k in (PLAYER_CTOR, PLAYER_DEPTH))
            and pa[PLAYER_INIT].count(f'const-wide/16 v5, {CURTAIN_MS:#x}') == 2,
            'First-frame curtain patch drift')
    hb = methods(patch_hud(old[HUD_SMALI].read_text(encoding='utf-8')))
    ha = methods(new[HUD_SMALI].read_text(encoding='utf-8'))
    def instructions(body):
        return [line.split('    # ', 1)[0] for line in without_debug_lines(body)]
    require(hb.keys() == ha.keys() and all(instructions(hb[k]) == instructions(ha[k]) for k in hb),
            'HUD canvas or inverse hit mapping drift')
    for name, (first, second) in expected_player.items():
        require(pa[name].index(first) < pa[name].index(second), f'Player hook out of order: {name}')
    teardown = pa[PLAYER_TEARDOWN]
    require(teardown.index('->setOnFrameAvailableListener(') < teardown.index('->stopForDestroy()V'),
            'Frame listener must be unregistered before XR and SurfaceTexture teardown')
    freeze = '\n'.join(without_debug_lines(pa[PLAYER_CURTAIN_FREEZE]))
    require(re.search(r'->exited:Z\s+if-nez v0, (:\w+)\s+iget-boolean v0, p0, \S+->isRunning:Z\s+'
                      r'if-nez v0, (:\w+)\s+\1\s+return-void\s+\2', freeze) is not None
            and freeze.index('return-void') < freeze.index('->curtainStarted:Z') < freeze.index('MpvBridge;->setProp('),
            'Late first-frame callbacks must be rejected before touching mpv')
    require(pa['public exitVr()V'].index('->detachMpvFromVrSurface()V')
            < pa['public exitVr()V'].index('->teardownXrOnly(Z)V')
            < pa['public exitVr()V'].index('->onVrExited('), 'Original mpv exit order lost')
    gen = list(secondary.rglob('*.smali'))
    require(gen and any(p.name == 'BrowserProbe.smali' for p in gen)
            and any(p.name == 'BrowserHandoff.smali' for p in gen)
            and all(p.name.startswith('BrowserProbe') or p.name == 'BrowserHandoff.smali' for p in gen),
            'Unexpected classes in second DEX (compile-time stubs must not be packaged)')
    text = (secondary / 'com/example/piliplus/browserprobe/BrowserProbe.smali').read_text(encoding='utf-8')
    for symbol in ('xrWorker:Landroid/os/Handler;', 'Landroid/os/HandlerThread;->getLooper()',
                   'Landroid/os/Handler;->post(Ljava/lang/Runnable;)Z',
                   '->enqueueOnXrWorker(Lcom/example/piliplus/browserprobe/BrowserProbe;)V',
                   'r34 reusable XR worker released task tid='):
        require(symbol in text, f'Missing persistent worker contract: {symbol}')
    require('Ljava/lang/Thread;-><init>' not in text and '->quit()' not in text
            and '->quitSafely()' not in text, 'XR task must not create or terminate a per-run worker')
    fallback = [body for body in methods(text).values() if 'Skipping stale Flutter foreground fallback' in body]
    require(len(fallback) == 1 and all(marker in fallback[0] for marker in (
        '->generation:J', '->resumed:Landroid/app/Activity;', '->isFinishing()Z', '->isDestroyed()Z',
        'Ljava/lang/Runnable;->run()V')), 'Missing foreground fallback lifecycle guards')
    for symbol in ('nativeRun(Landroid/app/Activity;Landroid/graphics/SurfaceTexture;III)I', 'stopRequested:Z',
                   'notifications:I', 'onConsumerReady()V', 'onFirstPresented()V',
                   'onXrTouch(IIFFJ)V', 'onXrBack(Z)V', 'onXrWheel(FFFJ)V', 'onXrSeek(IJ)V',
                   'cinemaPointerMode:I', 'onXrWake(J)V', 'updatePointerMode(Ljava/lang/String;)V',
                   'Landroid/app/Activity;->onBackPressed()V',
                   'Landroid/view/View;->onGenericMotionEvent(Landroid/view/MotionEvent;)Z',
                   'Landroid/view/MotionEvent$PointerCoords;->setAxisValue(IF)V',
                   'Landroid/view/View;->onTouchEvent(Landroid/view/MotionEvent;)Z', 'coverFlatContent(Landroid/app/Activity;)V',
                   'browserDensity(Landroid/view/View;FII)F', 'browserHeight(Landroid/view/View;II)I',
                   '->refreshViewport(Landroid/view/View;)V',
                   '->setForeground(Landroid/graphics/drawable/Drawable;)V'):
        require(symbol in text, f'JNI contract drift: {symbol}')
    print(f'{len(old) - len(changed)} unchanged r15 DEX classes; verified browser routes, internal player ownership '
          f'hooks and unchanged mpv exit order; BrowserRoute plus {len(gen)} secondary classes')
    print('Persistent browser HandlerThread: final DEX construction, queueing and no task-driven stop verified')
    print('Exit regression guards: stale foreground fallback and first-frame listener shutdown verified in DEX')
    print('Single-session cinema prototype: auto native launch suppressed; explicit native VR remains available')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['prepare', 'pack', 'verify', 'verify_dex'])
    parser.add_argument('paths', type=Path, nargs='+')
    args = parser.parse_args()
    {'prepare': prepare, 'pack': pack, 'verify': verify, 'verify_dex': verify_dex}[args.mode](*args.paths)
