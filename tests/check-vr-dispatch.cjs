// Run after a successful copy, save, revert, reload and revert on VR with RaceMenu.
// node tests/check-vr-dispatch.cjs path/to/Mirrorborn.log
const assert = require('node:assert/strict');
const fs = require('node:fs');
const lines = fs.readFileSync(process.argv[2], 'utf8').split(/\r?\n/);
const start = lines.findLastIndex(line => /Mirrorborn \S+ loaded; runtime/.test(line));
assert(start >= 0, 'No Mirrorborn session found');
const session = lines.slice(start);
assert(session.some(line => line.includes('RaceMenu post-dispatch workaround enabled')), 'Workaround not enabled');
let task;
const completed = new Set();
for (const line of session) {
    const thread = line.match(/\[thread (\d+)\]/)?.[1];
    assert(!/VR appearance (batch |scheduling )?(cancelled|aborted|disabled)|Cannot queue VR appearance/.test(line), line);
    const entry = line.match(/running post-dispatch, SKSE queue owner=(\d+)/);
    assert(!line.includes('VR OBody: skipped locked morph update'), line);
    if (line.includes('VR OBody: applying post-dispatch morphs')) {
        assert(task && task.thread === thread && !task.kind && line.endsWith('00000014'), line);
        task.kind = 'morph';
    } else if (line.includes('VR OBody: morphs returned')) {
        assert(task?.kind === 'morph' && task.thread === thread && line.endsWith('00000014'), line);
        task.success = true;
    } else if (entry) {
        assert(!task && thread && thread !== entry[1], line);
        task = { thread };
    } else if (/Diagnostic: (apply|revert) requested/.test(line)) {
        assert(task && task.thread === thread && !task.kind, line);
        task.kind = line.includes('revert requested') ? 'revert' : line.includes('load=true') ? 'load' : 'copy';
    } else if (line.includes('DoReset3D')) {
        assert(task?.kind && task.thread === thread, line);
        if (line.includes('calling DoReset3D')) task.called = true;
        if (line.includes('DoReset3D returned')) {
            assert(task.called, line);
            task.returned = true;
        }
    } else if (task && task.thread === thread && /Applied donor|Reverted copied appearance/.test(line)) {
        assert(task.returned, line);
        task.success = true;
    } else if (line.includes('VR appearance: post-dispatch task returned')) {
        assert(task && task.thread === thread, line);
        if (task.kind) {
            assert(task.success, `Incomplete ${task.kind}: ${line}`);
            completed.add(task.kind);
        }
        task = undefined;
    }
}
assert(!task, 'Last deferred operation did not return');
for (const kind of ['copy', 'revert', 'load']) assert(completed.has(kind), `Missing successful ${kind}`);
if (process.argv.includes('--obody')) {
    assert(session.some(line => line.includes('VR OBody: post-dispatch morph bridge enabled')), 'Missing OBody bridge');
    assert(completed.has('morph'), 'No completed player morph update');
}
console.log('Verified post-dispatch copy, revert and load reapply in the latest session.');
