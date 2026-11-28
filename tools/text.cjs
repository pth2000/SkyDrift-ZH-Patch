const fs = require('node:fs');
const path = require('node:path');
const zlib = require('node:zlib');

const archiveHeader = Buffer.from('5441434801000300', 'hex');
const flushMarker = Buffer.from('0000ffff', 'hex');
const resourceName = Buffer.from('game/localization/gl_texts.loc');
const localeHeader = Buffer.from('21636f6c00010000', 'hex');
const syncFlush = { finishFlush: zlib.constants.Z_SYNC_FLUSH };

function parseArchive(archive) {
  if (!archive.subarray(0, 8).equals(archiveHeader) || !archive.subarray(-4).equals(flushMarker)) {
    throw new Error('Expected a TACH 1.3 archive with a DEFLATE sync flush marker.');
  }
  const data = zlib.inflateRawSync(archive.subarray(8), { ...syncFlush, maxOutputLength: 8 * 1024 * 1024 });
  const sizeOffset = 8 + data.readUInt32BE(4);
  let pos = sizeOffset + 4;
  if (data.readUInt32BE(0) !== 1 || !data.subarray(sizeOffset - 38, sizeOffset - 8).equals(resourceName) ||
      data.readUInt32BE(sizeOffset) !== data.length - pos || !data.subarray(pos, pos + 8).equals(localeHeader)) {
    throw new Error('Expected the single gl_texts.loc resource from alltime_pc.exp.');
  }
  pos += localeHeader.length;

  function readCount() {
    const count = data.readUInt32BE(pos);
    pos += 4;
    return count;
  }

  function readString() {
    const start = pos;
    const length = readCount();
    const end = pos + length * 2;
    if (end > data.length) throw new Error(`String exceeds the resource at offset ${start}.`);
    const value = Buffer.from(data.subarray(pos, end)).swap16().toString('utf16le');
    pos = end;
    return { start, end, value };
  }

  function readStrings(count) {
    if (count > Math.floor((data.length - pos) / 4)) throw new Error(`Invalid string count at offset ${pos}.`);
    return Array.from({ length: count }, readString);
  }

  function readNames() {
    return readStrings(readCount()).map(({ value }) => value);
  }

  const languages = readNames();
  const platforms = readNames();
  if (languages.join(',') !== 'English,French,German,Italian,Spanish' || platforms.join(',') !== 'WIN32,X360,PS3') {
    throw new Error('The language or platform order differs from the supported release.');
  }
  const variables = readNames();
  readStrings(variables.length * platforms.length);

  const rows = new Map();
  const rowCount = readCount();
  for (let index = 0; index < rowCount; index++) {
    const key = readString().value;
    if (rows.has(key) || !/^[ -~]+$/.test(key)) throw new Error(`Unexpected or repeated text key: ${key}`);
    rows.set(key, readStrings(languages.length * platforms.length));
  }

  const charsetOffset = pos;
  const charCount = readCount();
  if (pos + charCount * 2 !== data.length) throw new Error('Unexpected character table length.');
  const charset = Array.from({ length: charCount }, (_, index) => data.readUInt16BE(pos + index * 2));
  return { data, sizeOffset, rows, charsetOffset, charset };
}

function encodeString(value) {
  const bytes = Buffer.from(value, 'utf16le').swap16();
  const field = Buffer.alloc(4 + bytes.length);
  field.writeUInt32BE(value.length);
  bytes.copy(field, 4);
  return field;
}

function placeholders(text) {
  return (text.match(/%[a-z0-9_]+%/gi) ?? []).sort().join('\n');
}

function packArchive(parsed, translations) {
  if (!Array.isArray(translations)) throw new Error('Expected an array of entries with key, en, and zh fields.');
  const edits = [];
  const translatedKeys = new Set();
  const charset = new Set(parsed.charset);

  for (const { key, en, zh } of translations) {
    const row = parsed.rows.get(key);
    if (!row || en !== row[0].value || typeof zh !== 'string') throw new Error(`Invalid entry or English source mismatch: ${key}`);
    if (translatedKeys.has(key)) throw new Error(`Repeated text key: ${key}`);
    translatedKeys.add(key);
    if (zh === '') continue;
    if (/[\x00-\x08\x0b\x0c\x0e-\x1f\ud800-\udfff]/.test(zh)) {
      throw new Error(`Unsupported control or non-BMP character in ${key}.`);
    }
    if (placeholders(en) !== placeholders(zh)) throw new Error(`A text placeholder changed in ${key}.`);
    if (zh === en) continue;

    const original = row[0]; // WIN32 English
    edits.push({ start: original.start, end: original.end, field: encodeString(zh) });
    for (const character of zh) {
      const code = character.charCodeAt(0);
      if (code >= 32) charset.add(code);
    }
  }

  if (edits.length === 0) return { data: parsed.data, count: 0 };
  edits.sort((a, b) => a.start - b.start);
  const parts = [];
  let cursor = 0;
  for (const { start, end, field } of edits) {
    parts.push(parsed.data.subarray(cursor, start), field);
    cursor = end;
  }
  const chars = [...charset].sort((a, b) => a - b);
  const charTable = Buffer.alloc(4 + chars.length * 2);
  charTable.writeUInt32BE(chars.length);
  chars.forEach((code, index) => charTable.writeUInt16BE(code, 4 + index * 2));
  parts.push(parsed.data.subarray(cursor, parsed.charsetOffset), charTable);

  const data = Buffer.concat(parts);
  data.writeUInt32BE(data.length - parsed.sizeOffset - 4, parsed.sizeOffset);
  return { data, count: edits.length };
}

module.exports = { parseArchive, packArchive };

if (require.main === module) {
  try {
    const [command, game, output, extra] = process.argv.slice(2);
    if (command !== 'export' || !game || !output || extra) {
      throw new Error('用法：node tools/text.cjs export <游戏目录> <输出.json>');
    }
    const { rows } = parseArchive(fs.readFileSync(path.join(game, 'exports', 'alltime_pc.exp')));
    const entries = [...rows].map(([key, [source]]) => ({ key, en: source.value, zh: '' }));
    fs.writeFileSync(output, JSON.stringify(entries, null, 2) + '\n', { flag: 'wx' });
    console.log(`已导出 ${entries.length} 条可翻译文本。`);
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}

