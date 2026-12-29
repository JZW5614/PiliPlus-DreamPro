// SPDX-License-Identifier: AGPL-3.0-only
// node cinema_effects_webgl.cjs <Chromium executable> <scratch directory>
const fs = require('node:fs');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { pathToFileURL } = require('node:url');

const [, , browser, scratch] = process.argv;
const host = path.join(__dirname, '..');
function shader(file, marker) {
  const source = fs.readFileSync(path.join(host, file), 'utf8');
  const start = source.indexOf('R"(#version 300 es', source.indexOf(marker));
  if (start < 0) throw new Error('Missing shader ' + marker);
  return source.slice(start + 3, source.indexOf(')"', start));
}

function run(shaders) {
  const gl = document.createElement('canvas').getContext('webgl2', { antialias: false });
  if (!gl) throw new Error('WebGL 2 unavailable');
  gl.viewport(0, 0, 1, 1);
  function compile(kind, source) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      throw new Error(gl.getShaderInfoLog(shader));
    }
    return shader;
  }
  function use(vertex, fragment) {
    const pipeline = gl.createProgram();
    gl.attachShader(pipeline, compile(gl.VERTEX_SHADER, vertex));
    gl.attachShader(pipeline, compile(gl.FRAGMENT_SHADER, fragment));
    gl.linkProgram(pipeline);
    if (!gl.getProgramParameter(pipeline, gl.LINK_STATUS)) {
      throw new Error(gl.getProgramInfoLog(pipeline));
    }
    gl.useProgram(pipeline);
    return name => gl.getUniformLocation(pipeline, name);
  }
  function pixel(expected) {
    const value = new Uint8Array(4);
    gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, value);
    if (gl.getError() !== gl.NO_ERROR ||
        expected?.some((channel, i) => Math.abs(channel - value[i]) > 3)) {
      throw new Error('Expected ' + expected + ', got ' + value);
    }
    return value;
  }
  const texture = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, texture);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  const red = [255, 0, 0], green = [0, 255, 0], blue = [0, 0, 255], black = [0, 0, 0];
  function upload(colors) {
    const rgba = new Uint8Array(colors.flatMap(rgb => [...rgb, 255]));
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 2, 2, 0, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
  }
  const pano = use(shaders.fullscreen, shaders.panorama);
  gl.uniform4f(pano('uSourceRect'), 0, 0, 1, 1);
  gl.uniform4f(pano('uFov'), -1, 1, -1, 1);
  const forward = [1, 0, 0, 0, 1, 0, 0, 0, 1];
  const reverse = [-1, 0, 0, 0, 1, 0, 0, 0, -1];
  function panorama(projection, stereo, eye, basis, expected) {
    gl.uniform1i(pano('uProjection'), projection);
    gl.uniform1i(pano('uStereo'), stereo);
    gl.uniform1i(pano('uEye'), eye);
    gl.uniformMatrix3fv(pano('uEyeToScreen'), false, basis);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    pixel(expected);
  }
  upload([red, blue, red, blue]);
  panorama(1, 1, 0, forward, red);
  panorama(1, 1, 1, forward, blue);
  panorama(1, 3, 0, forward, blue);
  panorama(1, 3, 1, forward, red);
  panorama(1, 0, 0, reverse, black);
  panorama(2, 1, 0, reverse, red);
  upload([green, green, blue, blue]);
  panorama(1, 2, 0, forward, blue);
  panorama(1, 2, 1, forward, green);

  const panel = use(shaders.panel, shaders.effects);
  gl.uniform4f(panel('uCursor'), -1, 0, 0, 0);
  gl.uniform4f(panel('uSourceRect'), 0, 0, 1, 1);
  gl.uniform1i(panel('uDepth'), 1);
  gl.activeTexture(gl.TEXTURE1);
  const depth = gl.createTexture();
  gl.bindTexture(gl.TEXTURE_2D, depth);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE,
                new Uint8Array([0, 0, 0, 255]));
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.activeTexture(gl.TEXTURE0);
  function panelAt(effect, u) {
    const left = -2 * u, right = 2 * (1 - u);
    gl.uniform4fv(panel('uClip[0]'), [left, -1, 0, 1, right, -1, 0, 1,
                                     left, 1, 0, 1, right, 1, 0, 1]);
    gl.uniform1i(panel('uEffect'), effect);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }
  upload([red, red, red, red]);
  panelAt(1, 0.2);
  const [intensity] = pixel();
  if (intensity < 40 || intensity > 85) throw new Error('Glow out of range: ' + intensity);
  pixel([intensity, 0, 0, intensity]);
  upload([blue, blue, blue, blue]);
  panelAt(1, 0.2);
  pixel([0, 0, intensity, intensity]);
  panelAt(1, 0.5);
  pixel([0, 0, 0, 0]);
  panelAt(2, 0.5);
  pixel([0, 0, 255, 255]);
  upload([black, black, black, black]);
  panelAt(2, 0.5);
  pixel([0, 0, 0, 0]);
}

const shaders = {
  fullscreen: shader('cinema_scene.h', 'sceneVertex[]'),
  panorama: shader('cinema_panorama.h', 'panoramaFragment[]'),
  panel: shader('browser_xr.cpp', 'bool initProjection()'),
  effects: shader('browser_xr.cpp', 'uniform vec4 uClip[4];'),
};
fs.mkdirSync(scratch, { recursive: true });
const html = path.resolve(scratch, 'cinema-effects.html');
fs.writeFileSync(html, '<!doctype html><pre id="result"></pre><script>' +
  'try { (' + run + ')(' + JSON.stringify(shaders) + ');' +
  'result.textContent = "PASS: panorama eyes, hemisphere, glow and spatial overlay";' +
  '} catch (e) { result.textContent = e.stack; }</script>');
const result = spawnSync(browser, [
  '--headless', '--no-first-run', '--disable-background-networking',
  '--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader',
  '--user-data-dir=' + path.resolve(scratch, 'browser-profile'),
  '--dump-dom', pathToFileURL(html).href,
], { encoding: 'utf8', timeout: 30000 });
if (result.error) throw result.error;
const summary = result.stdout.match(/<pre id="result">([\s\S]*?)<\/pre>/)?.[1];
console.log(summary || result.stderr);
if (!summary?.startsWith('PASS:')) process.exitCode = 1;
