const { spawnSync } = require('node:child_process');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const { parseArgs } = require('node:util');
const zlib = require('node:zlib');
const { parseArchive, packArchive } = require('./text.cjs');
const { loadGlyphs, patchFonts } = require('./font-archives.cjs');
const archives = require('./archives.json');

const root = path.resolve(__dirname, '..');
const buildDir = path.join(root, 'build');
const archiveLimit = 96 * 1024 * 1024;
const sha256 = (bytes) => crypto.createHash('sha256').update(bytes).digest('hex').toUpperCase();
const unpack = (bytes) => zlib.inflateRawSync(bytes.subarray(8), {
  finishFlush: zlib.constants.Z_SYNC_FLUSH, maxOutputLength: archiveLimit,
});

function loadTranslations(filename, parsed, glyphs) {
  const entries = JSON.parse(fs.readFileSync(filename, 'utf8').replace(/^\uFEFF/, ''));
  if (!Array.isArray(entries)) throw new Error('词表应为包含 key 和 zh 的 JSON 数组。');
  const codes = new Set(glyphs.get('Normal').map(({ code }) => code));
  const missing = new Set();
  const translations = entries.map((entry) => {
    if (entry === null || typeof entry.key !== 'string' || typeof entry.zh !== 'string') {
      throw new Error('每条译文都需要字符串类型的 key 和 zh。');
    }
    const row = parsed.rows.get(entry.key);
    if (!row) throw new Error(`词表中的文本键不存在：${entry.key}`);
    const en = row[0].value;
    if (entry.en !== undefined && entry.en !== en) throw new Error(`源文与游戏资源不一致：${entry.key}`);
    if (entry.zh !== en) {
      for (const character of entry.zh) {
        const code = character.codePointAt(0);
        if (code > 0x2122 && !codes.has(code)) missing.add(character);
      }
    }
    return { key: entry.key, en, zh: entry.zh };
  });
  if (missing.size) throw new Error(`附带字形缺少这些字符：${[...missing].join(' ')}`);
  return translations;
}

function makePayload(game, translationFile) {
  const originals = archives.map(({ file, sha256: expected, previous }) => {
    const bytes = fs.readFileSync(path.join(game, 'exports', file));
    if (sha256(bytes) !== expected) throw new Error(`资源校验失败：${file}。请使用支持版本的原版资源。`);
    return { file, bytes, expected, previous };
  });
  const chunks = [];
  const records = [];
  const glyphs = loadGlyphs();
  let payloadSize = 0;
  for (const { file, bytes, expected, previous = '' } of originals) {
    let raw, patched;
    if (file === 'alltime_pc.exp') {
      const parsed = parseArchive(bytes);
      raw = parsed.data;
      const { data, count } = packArchive(parsed, loadTranslations(translationFile, parsed, glyphs));
      if (!count) throw new Error('词表没有需要替换的文本。');
      patched = data;
      console.log(`已处理 ${count} 条译文。`);
    } else {
      raw = unpack(bytes);
      patched = patchFonts(file, raw, glyphs);
    }
    let prefix = 0;
    while (prefix < raw.length && prefix < patched.length && raw[prefix] === patched[prefix]) prefix++;
    let tail = 0;
    while (tail < raw.length - prefix && tail < patched.length - prefix &&
      raw[raw.length - 1 - tail] === patched[patched.length - 1 - tail]) tail++;
    const insert = patched.subarray(prefix, patched.length - tail);
    const chunk = zlib.deflateSync(insert, { level: 9 });
    const numbers = [raw.length, patched.length, prefix, raw.length - prefix - tail, insert.length, payloadSize, chunk.length];
    records.push(`    {L"${file}", "${expected}", "${sha256(patched)}", "${previous}", ${numbers.map((n) => `${n}u`).join(', ')}},`);
    chunks.push(chunk);
    payloadSize += chunk.length;
  }

  const manifest = [`#define PAYLOAD_LENGTH ${payloadSize}u`, 'static const Patch patches[] = {', ...records, '};', ''];
  fs.writeFileSync(path.join(buildDir, 'manifest.h'), manifest.join('\n'));
  return Buffer.concat(chunks);
}

function run(zig, args) {
  const result = spawnSync(zig, args, {
    cwd: buildDir,
    stdio: 'inherit',
    env: { ...process.env, ZIG_GLOBAL_CACHE_DIR: path.join(buildDir, 'zig-cache') },
  });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`Zig ${args[0]} 失败（${result.status ?? result.signal}）。`);
}

function compile(zig, zlibDir) {
  const zigLib = path.join(path.dirname(zig), 'lib', 'libc');
  const importDefs = path.join(zigLib, 'mingw', 'lib32');
  const importLibs = [];
  for (const dll of ['kernel32', 'user32', 'gdi32', 'msvcrt']) {
    const library = path.join(buildDir, `${dll}.lib`);
    const definition = dll === 'msvcrt' ? path.join(__dirname, 'msvcrt.def') : path.join(importDefs, `${dll}.def`);
    run(zig, ['dlltool', '-m', 'i386', '-k', '-d', definition, '-l', library]);
    importLibs.push(library);
  }
  const zlibFiles = ['adler32', 'crc32', 'deflate', 'trees', 'inflate', 'inffast', 'inftrees', 'uncompr', 'zutil'];
  const launcher = path.join(buildDir, 'launcher.exe');
  run(zig, [
    'cc', '-target', 'x86-windows-gnu', '-O2', '-s', '-nostdlib', '-fno-stack-protector',
    '-isystem', path.join(zigLib, 'include', 'any-windows-any'),
    '-Wl,--subsystem,windows,--entry,patch_entry@0', '-I', zlibDir, '-I', buildDir,
    path.join(root, 'src', 'main.c'), path.join(root, 'src', 'installer.c'),
    ...zlibFiles.map((name) => path.join(zlibDir, `${name}.c`)), ...importLibs, '-o', launcher,
  ]);
  return fs.readFileSync(launcher);
}

function main() {
  const { values } = parseArgs({ options: {
    game: { type: 'string' }, translations: { type: 'string' }, zig: { type: 'string' }, zlib: { type: 'string' },
  } });
  if (!values.game || !values.translations || !values.zig || !values.zlib) {
    throw new Error('用法：node tools/build.cjs --game <游戏目录> --translations <词表.json> --zig <zig.exe 路径> --zlib <zlib 源码目录>');
  }
  fs.mkdirSync(buildDir, { recursive: true });
  const payload = makePayload(path.resolve(values.game), path.resolve(values.translations));
  const launcher = compile(path.resolve(values.zig), path.resolve(values.zlib));
  const result = path.join(buildDir, 'SkyDrift-Tool.exe');
  fs.writeFileSync(result, Buffer.concat([launcher, payload]));
  console.log(`已构建 ${result}`);
}

try {
  main();
} catch (error) {
  console.error(error.message);
  process.exitCode = 1;
}
