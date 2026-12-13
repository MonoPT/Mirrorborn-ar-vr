// Assemble the VR test mod from an xmake DLL and two compiled Papyrus scripts.
const fs = require('node:fs');
const path = require('node:path');

const [dll, pexDirectory, output] = process.argv.slice(2);
if (!dll || !pexDirectory || !output) {
    throw new Error('Usage: node scripts/package-mcm.cjs <DLL> <PEX directory> <output directory>');
}
const scripts = ['MirrorbornMCM', 'MirrorbornNative'];
for (const input of [dll, ...scripts.map(name => path.join(pexDirectory, `${name}.pex`))]) {
    if (!fs.statSync(input).isFile()) throw new Error(`Not a file: ${input}`);
}

const u16 = n => { const b = Buffer.alloc(2); b.writeUInt16LE(n); return b; };
const u32 = n => { const b = Buffer.alloc(4); b.writeUInt32LE(n); return b; };
const cat = (...parts) => Buffer.concat(parts.map(p => typeof p === 'string' ? Buffer.from(p) : p));
const sub = (type, data) => cat(type, u16(data.length), data);
const zstr = text => Buffer.from(`${text}\0`);
const record = (type, id, data) => cat(type, u32(data.length), u32(0), u32(id), u32(0), u16(44), u16(0), data);

const masters = ['Skyrim.esm', 'SkyUI_SE.esp'];
const localQuestId = 0x800;
const questId = masters.length * 0x1000000 + localQuestId;
const header = Buffer.alloc(12);
header.writeFloatLE(1.7);
header.writeUInt32LE(2, 4); // One GRUP and one QUST.
header.writeUInt32LE(localQuestId + 1, 8);
const pluginHeader = record('TES4', 0, cat(sub('HEDR', header),
    ...masters.flatMap(name => [sub('MAST', zstr(name)), sub('DATA', Buffer.alloc(8))])));

// A Start Game Enabled quest with one attached script, no properties,
// fragments, stages or aliases. SEQ starts it on existing saves too.
const script = Buffer.from('MirrorbornMCM');
const vmad = cat(u16(5), u16(2), u16(1), u16(script.length), script,
    Buffer.alloc(3), Buffer.from([2]), Buffer.alloc(6));
const quest = record('QUST', questId, cat(
    sub('EDID', zstr('MirrorbornMCMQuest')),
    sub('VMAD', vmad),
    sub('FULL', zstr('Mirrorborn Configuration')),
    sub('DNAM', Buffer.from([0x11, 0x01, 0, 0xff, 0, 0, 0, 0, 0, 0, 0, 0])),
    sub('NEXT', Buffer.alloc(0)), sub('ANAM', u32(0))));
const group = cat('GRUP', u32(24 + quest.length), 'QUST', Buffer.alloc(12), quest);

for (const dir of ['SKSE/Plugins', 'Scripts', 'SEQ']) fs.mkdirSync(path.join(output, dir), { recursive: true });
fs.copyFileSync(dll, path.join(output, 'SKSE/Plugins/Mirrorborn.dll'));
for (const name of scripts) fs.copyFileSync(path.join(pexDirectory, `${name}.pex`), path.join(output, 'Scripts', `${name}.pex`));
fs.writeFileSync(path.join(output, 'MirrorbornMCM.esp'), cat(pluginHeader, group));
fs.writeFileSync(path.join(output, 'SEQ/MirrorbornMCM.seq'), u32(questId));
