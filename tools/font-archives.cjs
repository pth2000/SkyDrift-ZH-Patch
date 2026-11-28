const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const zlib = require('node:zlib');
const fonts = require('./font.cjs');

const shared = 'game/gfx/interface/final/gfxfontlib.gfx';
const targets = new Map([
  ['common_pc.exp', [shared, 'Myriad Pro Cond', 'Bauer', 'Bauer-mainmenu']],
  ['sf_alltime_pc.exp', ['game/gfx/interface/final/howtoplay/howtoplay.gfx', 'Bauer-mainmenu']],
  ['sf_frontend_0_pc.exp', ['game/gfx/interface/final/credits/credits.gfx', 'Bauer']],
  ['sf_ingameonly_pc.exp', ['game/gfx/interface/hud/hudbegin.gfx', 'Myriad Pro Cond', 'Bauer']],
  ['splash_screen_pc.exp', ['game/gfx/interface/splash_screen/splash_screen.gfx', 'Myriad Pro Cond']],
]);
const weight = { 'Myriad Pro Cond': 'Normal', Bauer: 'Medium', 'Bauer-mainmenu': 'Bold' };
function loadGlyphs() {
  return new Map(Object.values(weight).map((name) => {
    const outlinePath = path.join(__dirname, '..', 'assets', 'glyphs', name + '.json');
    const outlines = JSON.parse(fs.readFileSync(outlinePath, 'utf8'));
    return [name, Object.entries(outlines).map(([code, outline]) => fonts.encodeGlyph(Number(code), outline))];
  }));
}

function location(data, name) {
  const position = data.indexOf(name);
  assert.ok(position >= 4, `Missing ${name}`);
  assert.equal(data.indexOf(name, position + name.length), -1, `Repeated resource ${name}`);
  assert.equal(data.readUInt32BE(position - 4), name.length, name);
  const offset = position + name.length + 12;
  const length = data.readUInt32BE(offset - 4);
  assert.equal(data.toString('ascii', offset, offset + 3), 'CFX', name);
  assert.ok(data.length >= offset + length, name);
  return { offset, length };
}

function nameOfFont(tag) {
  return tag.data.toString('utf8', 5, 5 + tag.data[4]).replace(/\0$/, '');
}

function replaceMovieFonts(movie, faces, glyphs) {
  const view = fonts.unpackMovie(movie);
  const found = [];
  const updated = view.tags.map((tag) => {
    if (tag.type !== 75 || !faces.includes(nameOfFont(tag))) return tag.encoded;
    const face = fonts.readFont(tag.data);
    found.push(face.name);
    assert.equal(face.glyphs.at(-1).code, 0x2122, face.name);
    const addition = glyphs.get(weight[face.name]);
    const encoded = fonts.encodeFont({ ...face, glyphs: [...face.glyphs, ...addition] });
    const check = fonts.readFont(encoded);
    assert.deepEqual(check.glyphs.slice(0, face.glyphs.length), face.glyphs);
    assert.deepEqual(check.glyphs.slice(face.glyphs.length), addition);
    assert.deepEqual(check.metrics, face.metrics);
    assert.deepEqual(check.kern, face.kern);
    return fonts.encodeTag(75, encoded);
  });
  assert.deepEqual(found.sort(), [...faces].sort());
  const body = Buffer.concat([view.prefix, ...updated]);
  const header = Buffer.from(movie.subarray(0, 8));
  header.writeUInt32LE(body.length + 8, 4);
  const packed = Buffer.concat([header, zlib.deflateSync(body, { level: 9 })]);
  const patched = fonts.unpackMovie(packed);
  assert.equal(patched.tags.length, view.tags.length);
  for (const [index, oldTag] of view.tags.entries()) {
    if (oldTag.type !== 75 || !faces.includes(nameOfFont(oldTag))) assert.deepEqual(patched.tags[index].encoded, oldTag.encoded);
  }
  return packed;
}

function patchFonts(file, raw, glyphs) {
  const [movieName, ...faces] = targets.get(file);
  const { offset, length } = location(raw, movieName);
  const nextMovie = replaceMovieFonts(raw.subarray(offset, offset + length), faces, glyphs);
  const size = Buffer.alloc(4);
  size.writeUInt32BE(nextMovie.length);
  const edited = Buffer.concat([raw.subarray(0, offset - 4), size, nextMovie, raw.subarray(offset + length)]);
  const updated = location(edited, movieName);
  assert.equal(updated.offset, offset, file);
  assert.equal(updated.length, nextMovie.length, file);
  return edited;
}

module.exports = { loadGlyphs, patchFonts };
