const zlib = require('node:zlib');
const fontNames = ['Myriad Pro Cond', 'Bauer', 'Bauer-mainmenu'];

function unpackMovie(movie) {
  if (movie.toString('ascii', 0, 3) !== 'CFX') throw new Error('Unexpected font movie signature');
  const body = zlib.inflateSync(movie.subarray(8), { maxOutputLength: 16 * 1024 * 1024 });
  if (movie.readUInt32LE(4) !== body.length + 8) throw new Error('Invalid font movie length');
  const tagStart = Math.ceil((5 + (body[0] >> 3) * 4) / 8) + 4;
  let offset = tagStart;
  const tags = [];
  while (offset < body.length) {
    const start = offset;
    const header = body.readUInt16LE(offset);
    offset += 2;
    let size = header & 63;
    if (size === 63) {
      size = body.readUInt32LE(offset);
      offset += 4;
    }
    if (offset + size > body.length) throw new Error('Invalid GFX tag length');
    tags.push({ type: header >> 6, data: body.subarray(offset, offset + size), encoded: body.subarray(start, offset + size) });
    offset += size;
  }
  if (tags.at(-1)?.type !== 0) throw new Error('Missing GFX end tag');
  return { prefix: body.subarray(0, tagStart), tags };
}

function readFont(data) {
  const nameLength = data[4];
  const nameEnd = 5 + nameLength;
  const name = data.toString('utf8', 5, nameEnd).replace(/\0$/, '');
  if ((data[2] & 0x84) !== 0x84 || !fontNames.includes(name)) throw new Error(`Unexpected font format for ${name}`);

  const count = data.readUInt16LE(nameEnd);
  const offsetWidth = data[2] & 0x08 ? 4 : 2;
  const tableStart = nameEnd + 2;
  const offsets = Array.from({ length: count + 1 }, (_, index) => (
    tableStart + data.readUIntLE(tableStart + index * offsetWidth, offsetWidth)
  ));
  const codeStart = offsets.at(-1);
  const metricsStart = codeStart + count * 2;
  const advanceStart = metricsStart + 6;
  let boundsStart = advanceStart + count * 2;
  const glyphs = [];
  for (let index = 0; index < count; index++) {
    if (offsets[index] >= offsets[index + 1] || boundsStart >= data.length) throw new Error(`Invalid glyph table in ${name}`);
    const boundLength = Math.ceil((5 + (data[boundsStart] >> 3) * 4) / 8);
    glyphs.push({
      code: data.readUInt16LE(codeStart + index * 2),
      shape: data.subarray(offsets[index], offsets[index + 1]),
      advance: data.readInt16LE(advanceStart + index * 2),
      bounds: data.subarray(boundsStart, boundsStart + boundLength),
    });
    boundsStart += boundLength;
  }
  const kern = data.subarray(boundsStart);
  if (kern.length < 2 || kern.readUInt16LE(0) * 6 + 2 !== kern.length) throw new Error(`Invalid kerning table in ${name}`);
  return { name, prefix: data.subarray(0, nameEnd), metrics: data.subarray(metricsStart, advanceStart), glyphs, kern };
}

class BitWriter {
  constructor() {
    this.bytes = [];
    this.byte = 0;
    this.used = 0;
  }

  write(value, size) {
    for (let bit = size - 1; bit >= 0; bit--) {
      this.byte = (this.byte << 1) | ((value >> bit) & 1);
      this.used++;
      if (this.used === 8) {
        this.bytes.push(this.byte);
        this.byte = 0;
        this.used = 0;
      }
    }
  }

  buffer() {
    if (this.used) this.write(0, 8 - this.used);
    return Buffer.from(this.bytes);
  }
}

function signedWidth(values) {
  let size = 2;
  for (const value of values) {
    if (!Number.isSafeInteger(value) || Math.abs(value) > 65535) throw new Error('Invalid shape coordinate');
    while (value < -(2 ** (size - 1)) || value >= 2 ** (size - 1)) size++;
  }
  return size;
}

function encodeGlyph(code, { advance, contours }) {
  if (!Number.isInteger(code) || code <= 0x2122 || code > 0xffff || !Number.isInteger(advance) || advance < 0 || advance > 32767) {
    throw new Error(`Invalid added glyph ${code}`);
  }
  const shape = new BitWriter();
  shape.write(0x10, 8); // One fill index bit and no line index bits.
  const bounds = [Infinity, -Infinity, Infinity, -Infinity];
  for (const [index, contour] of contours.entries()) {
    const [x, y] = contour;
    if (contour.length < 6 || contour.length % 2) throw new Error(`Invalid contour for U+${code.toString(16)}`);
    const moveWidth = signedWidth([x, y]);
    shape.write(index === 0 ? 0b000011 : 0b000001, 6);
    shape.write(moveWidth, 5);
    shape.write(x, moveWidth);
    shape.write(y, moveWidth);
    if (index === 0) shape.write(1, 1);

    let lastX = x;
    let lastY = y;
    for (let point = 2; point <= contour.length; point += 2) {
      const currentX = contour[point % contour.length];
      const currentY = contour[(point % contour.length) + 1];
      const dx = currentX - lastX;
      const dy = currentY - lastY;
      if (dx || dy) {
        const width = signedWidth([dx, dy]);
        shape.write(0b11, 2);
        shape.write(width - 2, 4);
        shape.write(1, 1); // General straight edge with both deltas.
        shape.write(dx, width);
        shape.write(dy, width);
      }
      bounds[0] = Math.min(bounds[0], currentX);
      bounds[1] = Math.max(bounds[1], currentX);
      bounds[2] = Math.min(bounds[2], currentY);
      bounds[3] = Math.max(bounds[3], currentY);
      lastX = currentX;
      lastY = currentY;
    }
  }
  shape.write(0, 6);
  const rectangle = new BitWriter();
  if (contours.length) {
    const width = signedWidth(bounds);
    rectangle.write(width, 5);
    for (const value of bounds) rectangle.write(value, width);
  } else {
    rectangle.write(0, 5);
  }
  return { code, advance, shape: shape.buffer(), bounds: rectangle.buffer() };
}

function encodeFont({ prefix, glyphs, metrics, kern }) {
  const table = Buffer.alloc((glyphs.length + 1) * 4);
  const count = Buffer.alloc(2);
  const codes = Buffer.alloc(glyphs.length * 2);
  const advances = Buffer.alloc(glyphs.length * 2);
  const header = Buffer.from(prefix);
  header[2] |= 0x08; // Use 32-bit offsets for the enlarged shape table.
  count.writeUInt16LE(glyphs.length);
  let offset = table.length;
  for (const [index, glyph] of glyphs.entries()) {
    table.writeUInt32LE(offset, index * 4);
    codes.writeUInt16LE(glyph.code, index * 2);
    advances.writeInt16LE(glyph.advance, index * 2);
    offset += glyph.shape.length;
  }
  table.writeUInt32LE(offset, glyphs.length * 4);
  return Buffer.concat([header, count, table, ...glyphs.map((glyph) => glyph.shape), codes, metrics, advances, ...glyphs.map((glyph) => glyph.bounds), kern]);
}

function encodeTag(type, data) {
  const header = Buffer.alloc(6);
  header.writeUInt16LE((type << 6) | 63, 0);
  header.writeUInt32LE(data.length, 2);
  return Buffer.concat([header, data]);
}

module.exports = { unpackMovie, readFont, encodeGlyph, encodeFont, encodeTag };
