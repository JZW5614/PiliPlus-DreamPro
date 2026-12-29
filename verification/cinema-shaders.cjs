// Run with Node.js. Open the generated HTML in a WebGL 2 browser.
const fs = require('node:fs');
const path = require('node:path');

function shader(file, name) {
  const source = fs.readFileSync(path.join(__dirname, '../host', file), 'utf8');
  const prefix = name + '[] = R"(';
  const start = source.indexOf(prefix);
  if (start < 0) throw new Error('Shader not found: ' + name);
  return source.slice(start + prefix.length).split(')";', 1)[0];
}

function run(shaders) {
  const gl = document.createElement('canvas').getContext('webgl2', {antialias: false});
  if (!gl) throw new Error('WebGL 2 unavailable');
  function compile(kind, source) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(shader));
    return shader;
  }
  function use(fragment) {
    const program = gl.createProgram();
    gl.attachShader(program, compile(gl.VERTEX_SHADER, shaders.vertex));
    gl.attachShader(program, compile(gl.FRAGMENT_SHADER, fragment));
    gl.linkProgram(program);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(program));
    gl.useProgram(program);
    return name => gl.getUniformLocation(program, name);
  }
  function texture(width, height, data) {
    const texture = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA,
        gl.UNSIGNED_BYTE, data && new Uint8Array(data.flat()));
    return texture;
  }
  function pixel(expected, x = 0, y = 0) {
    const value = new Uint8Array(4);
    gl.readPixels(x, y, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, value);
    const error = gl.getError();
    if (error || expected?.some((channel, i) => Math.abs(channel - value[i]) > 3)) {
      throw new Error('Expected ' + expected + ', got ' + value + ' (GL error ' + error + ')');
    }
    return value;
  }
  const red = [255, 0, 0, 255], blue = [0, 0, 255, 255];
  const green = [0, 255, 0, 255], black = [0, 0, 0, 255];
  const forward = [1, 0, 0, 0, 1, 0, 0, 0, 1];
  const reverse = [-1, 0, 0, 0, 1, 0, 0, 0, -1];
  const toRight = [0, 0, 1, 0, 1, 0, -1, 0, 0];
  const fbo = gl.createFramebuffer();
  function target(tex, width, height) {
    gl.bindFramebuffer(gl.FRAMEBUFFER, tex ? fbo : null);
    if (tex) gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
    gl.viewport(0, 0, width, height);
  }
  function draw() {
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }
  target(null, 1, 1);
  const pano = use(shaders.panorama);
  const sbs = texture(2, 2, [red, blue, red, blue]);
  const tb = texture(2, 2, [green, green, blue, blue]);
  function panorama(source, projection, region, basis, expected, fov = [-1, 1, -1, 1]) {
    gl.bindTexture(gl.TEXTURE_2D, source);
    gl.uniform4fv(pano('uEyeRect'), region);
    gl.uniform4fv(pano('uFov'), fov);
    gl.uniform1i(pano('uProjection'), projection);
    gl.uniformMatrix3fv(pano('uEyeToScreen'), false, basis);
    draw();
    pixel(expected);
  }
  panorama(sbs, 1, [0, 0, .5, 1], forward, red, [20, 22, -1, 1]);
  panorama(sbs, 1, [.5, 0, .5, 1], forward, blue, [-22, -20, -1, 1]);
  panorama(tb, 1, [0, .5, 1, .5], forward, blue, [-1, 1, -22, -20]);
  panorama(tb, 1, [0, 0, 1, .5], forward, green, [-1, 1, 20, 22]);
  panorama(sbs, 1, [0, 0, .5, 1], reverse, black);
  panorama(sbs, 2, [0, 0, .5, 1], reverse, red);
  panorama(sbs, 3, [.5, 0, .5, 1], forward, blue);
  panorama(sbs, 3, [.5, 0, .5, 1], reverse, black);
  const dm = use(shaders.danmaku);
  gl.bindTexture(gl.TEXTURE_2D, sbs);
  gl.uniform4f(dm('uSourceRect'), 0, 0, 1, 1);
  gl.uniform1f(dm('uRadius'), 4);
  gl.uniform1f(dm('uBandHeight'), 4 * Math.PI * 2 * 480 / 3664);
  gl.uniform3f(dm('uOrigin'), 0, 0, 0);
  gl.uniform4f(dm('uFov'), -1, 1, 0.1, 0.2);
  gl.uniformMatrix3fv(dm('uEyeToRoom'), false, toRight);
  draw();
  pixel(blue);
  gl.uniformMatrix3fv(dm('uEyeToRoom'), false, reverse);
  gl.uniform4f(dm('uFov'), 0.5, 0.7, 0.1, 0.2);
  draw();
  pixel(red);
  gl.uniform4f(dm('uFov'), -1, 1, -0.2, -0.1);
  draw();
  pixel([0, 0, 0, 0]);
  const sample = use(shaders.ambientSample);
  const bands = texture(64, 4);
  const blurred = texture(64, 4);
  const current = texture(64, 4);
  gl.uniform4f(sample('uVideoRect'), 0, 0, 1, 1);
  gl.uniform1f(sample('uAspect'), 1);
  gl.uniform1i(sample('uPrevious'), 1);
  function pass(input, output, mode, offset = 0) {
    target(output, 64, 4);
    gl.bindTexture(gl.TEXTURE_2D, input);
    gl.uniform1i(sample('uPass'), mode);
    gl.uniform1f(sample('uOffset'), offset);
    draw();
  }
  pass(sbs, bands, 0);
  pixel(red, 2, 0);
  pixel(blue, 62, 0);
  pass(bands, blurred, 1, 4.2);
  pixel(red, 2, 0);
  pixel(blue, 62, 0);
  gl.activeTexture(gl.TEXTURE1);
  gl.bindTexture(gl.TEXTURE_2D, bands);
  gl.activeTexture(gl.TEXTURE0);
  gl.uniform1i(sample('uReset'), 1);
  gl.uniform1f(sample('uAlpha'), 0.55);
  pass(blurred, current, 2);
  pixel([140, 0, 0, 255], 2, 0);
  pixel([0, 0, 140, 255], 62, 0);
  const previous = texture(64, 4);
  gl.activeTexture(gl.TEXTURE1);
  gl.bindTexture(gl.TEXTURE_2D, current);
  gl.activeTexture(gl.TEXTURE0);
  gl.uniform1i(sample('uReset'), 0);
  gl.uniform1f(sample('uAlpha'), 1);
  gl.uniform1f(sample('uMaxLumaDelta'), 0.03);
  const bright = texture(1, 1, [green]);
  pass(bright, previous, 2);
  // The initial red luma is 0.55 * 0.2126, so a bright green cut may reach ~0.147.
  pixel([0, 52, 0, 255], 2, 0);
  target(null, 1, 1);
  const glow = use(shaders.ambientGlow);
  gl.bindTexture(gl.TEXTURE_2D, current);
  gl.activeTexture(gl.TEXTURE1);
  gl.bindTexture(gl.TEXTURE_2D, current);
  gl.activeTexture(gl.TEXTURE0);
  gl.uniform1i(glow('uFar'), 1);
  gl.uniformMatrix3fv(glow('uEyeToScreen'), false, forward);
  gl.uniform3f(glow('uOrigin'), 0, 0, 3.25);
  gl.uniform2f(glow('uScreenSize'), 2, 1);
  gl.uniform4f(glow('uFov'), .40, .42, -.01, .01);
  draw();
  const halo = pixel();
  if (halo[2] < 20 || halo[2] <= halo[0]) throw new Error('Expected blue glow on the right: ' + halo);
  gl.uniform4f(glow('uFov'), -.01, .01, -.01, .01);
  draw();
  pixel([0, 0, 0, 0]);
}

const shaders = {
  vertex: shader('cinema_scene.h', 'sceneVertex'),
  panorama: shader('cinema_panorama.h', 'panoramaFragment'),
  danmaku: shader('cinema_danmaku.h', 'danmakuFragment'),
  ambientSample: shader('cinema_ambient.h', 'ambientSampleFragment'),
  ambientGlow: shader('cinema_ambient.h', 'ambientGlowFragment'),
};
if (!process.argv[2]) throw new Error('Specify the output HTML path');
fs.writeFileSync(process.argv[2], `<!doctype html><pre id="result"></pre><script>
try {
  (${run.toString()})(${JSON.stringify(shaders)});
  document.getElementById('result').textContent = 'PASS: stereo boundaries, fisheye, surround danmaku, Lumi edge history';
} catch (error) {
  document.getElementById('result').textContent = error.stack;
}
</script>`);
