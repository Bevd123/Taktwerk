// Runs the web version's Sequencer on a project with a recording fake graph and dumps what it schedules.
// node dump_js.mjs <web root> <defs.json> <project.json> <out.json>
import { readFileSync, writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
import { join, resolve } from 'node:path';

const [web, defsFile, projectFile, outFile] = process.argv.slice(2);
const mod = f => import(pathToFileURL(resolve(join(web, 'js', f))).href);
globalThis.requestAnimationFrame = () => 0;
const st = await mod('core/store.js'), reg = await mod('core/registry.js'), { Sequencer } = await mod('audio/sequencer.js');
const defs = JSON.parse(readFileSync(defsFile, 'utf8'));
for (const d of defs.instruments) reg.registerInstrument(d);
for (const d of defs.effects) reg.registerEffect(d);
const raw = JSON.parse(readFileSync(projectFile, 'utf8'));
delete raw.audio;
st.loadProject(raw);
const P = st.S.project, ch = id => P.channels.findIndex(c => c.id === id);
const out = { notes: [], slides: [], params: [], clips: [] };
let now = 0;
const graph = {
  tempo: P.tempo, transport() { },
  apply(target, value, time) { if (target === 'tempo') this.tempo = value; out.params.push({ target, value, time }); },
  note(id, n) { if (n.key >= 0 && n.key <= 127) out.notes.push({ ch: ch(id), key: n.key, vel: n.vel, time: n.time, dur: n.dur }); },
  slide(id, n) { out.slides.push({ ch: ch(id), key: n.key, time: n.time, dur: n.dur }); },
  startClip(c, time, tick) { out.clips.push({ clip: P.clips.indexOf(c), time, tick }); return { stop() { } }; },
};
const seq = new Sequencer({
  graph, project: () => P, mode: () => 'song', patternId: () => P.patterns[0].id, paramDef: st.paramDef,
  patLen: p => st.patLen(p, P), songLen: () => st.songLen(P), barTicks: () => st.barTicks(P), loop: () => false,
});
const end = st.songLen(P);
seq.range = () => [0, end];
seq.start(0, now);
seq.advance(1e9);
out.seconds = seq.time;
writeFileSync(outFile, JSON.stringify(out));
