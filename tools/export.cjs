// Exports parameters, presets, samples, demo projects and reference audio from the web version.
// NODE_PATH=$(npm root -g) node tools/export.cjs [assets|inst|fx|demos] [port]    web version expected in ../taktwerk
const { spawn } = require('child_process'), { chromium } = require('playwright'), fs = require('fs'), path = require('path');
const R = path.join(__dirname, '..'), WEB = process.env.TK_WEB || path.join(R, '../taktwerk'), what = process.argv[2] || 'assets', port = process.argv[3] || '8600'; let srv;
const wav16 = (chs, sr) => { const n = chs[0].length, c = chs.length, b = Buffer.alloc(44 + n * c * 2); b.write('RIFF', 0); b.writeUInt32LE(36 + n * c * 2, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(c, 22); b.writeUInt32LE(sr, 24); b.writeUInt32LE(sr * c * 2, 28); b.writeUInt16LE(c * 2, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(n * c * 2, 40); for (let i = 0, o = 44; i < n; i++) for (const q of chs) { b.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(q[i] * 32767))), o); o += 2; } return b; };
const put = (f, d) => { fs.mkdirSync(path.dirname(path.join(R, f)), { recursive: true }); fs.writeFileSync(path.join(R, f), d); };
(async () => {
  srv = spawn('node', [path.join(WEB, 'test/serve.mjs'), port]); await new Promise(r => srv.stdout.once('data', r)); const b = await chromium.launch(), p = await b.newPage(); p.on('pageerror', e => console.log('PE', e.message));
  await p.exposeFunction('putWav', (f, chs, sr) => put(f, wav16(chs.map(s => new Float32Array(Uint8Array.from(Buffer.from(s, 'base64')).buffer)), sr))); await p.exposeFunction('putText', (f, t) => put(f, t));
  await p.goto(`http://localhost:${port}/test/pages/blank.html`);
  await p.evaluate(async what => {
    await import('/js/audio/instruments/index.js'); await import('/js/audio/effects/index.js'); const reg = await import('/js/core/registry.js'), st = await import('/js/core/store.js'), { DEMOS } = await import('/js/demos.js'), { Samples } = await import('/js/audio/samples.js'), { BUILTIN } = await import('/js/audio/builtin-samples.js'), { loadWorklets } = await import('/js/audio/worklets.js'), RD = await import('/js/audio/render.js');
    const b64 = f => { const u = new Uint8Array(f.buffer, f.byteOffset, f.byteLength); let s = ''; for (let i = 0; i < u.length; i += 32768) s += String.fromCharCode(...u.subarray(i, i + 32768)); return btoa(s); }, save = (f, buf) => putWav(f, Array.from({ length: buf.numberOfChannels }, (_, i) => b64(buf.getChannelData(i).slice())), buf.sampleRate);
    const SR = 44100, dflt = d => Object.fromEntries(d.params.map(q => [q.id, q.def]));
    if (what === 'assets') {
      const strip = d => ({ id: d.id, name: d.name, cat: d.cat, desc: d.desc, data: d.data || {}, groups: d.groups || [], params: d.params.map(({ id, name, min, max, def, step, curve, unit, options }) => ({ id, name, min: min ?? 0, max: max ?? (options ? options.length - 1 : 1), def, step, curve, unit, options })), presets: (d.presets || []).map(q => ({ name: q.name, cat: q.cat || '', params: q.params || {}, data: q.data })) });
      await putText('assets/defs.json', JSON.stringify({ instruments: [...reg.INSTRUMENTS.values()].map(strip), effects: [...reg.EFFECTS.values()].map(strip) }));
      for (const s of BUILTIN) { const x = Samples.get(s.id); await save('assets/samples/' + s.id.slice(3) + '.wav', x); } await putText('assets/samples/index.json', JSON.stringify(BUILTIN.map(s => ({ id: s.id, file: s.id.slice(3) + '.wav', name: s.name, cat: s.cat, bpm: s.loop?.bpm || 0, bars: s.loop?.bars || 0 }))));
      for (const d of DEMOS) { st.loadProject(d.build()); await putText('assets/demos/' + d.id + '.json', JSON.stringify(st.S.project)); }
    }
    if (what === 'inst') for (const d of reg.INSTRUMENTS.values()) await Promise.all([{ name: 'Default', params: {} }, ...d.presets].map(async (q, i) => {
      const c = new OfflineAudioContext(2, SR * 3, SR), g = c.createGain(); g.channelCount = 2; g.channelCountMode = 'explicit'; g.connect(c.destination); const x = d.create(c, { out: g, params: { ...dflt(d), ...q.params }, data: structuredClone(q.data || d.data || {}), sample: id => Samples.get(id), bpm: () => 120 });
      const pads = ['drumpad', 'slicer'].includes(d.id), K = pads ? [[60], [62], [64]] : [[45], [57], [60, 64, 67]]; [2160, 35312, 70512].forEach((s, k) => K[k].forEach(key => x.noteOn({ key, vel: .8, pan: 0, fine: 0, time: s / SR, dur: .5 }))); await save(`reference/inst/${d.id}/${i}.wav`, await c.startRendering());
    }));
    if (what === 'fx') {
      const n = SR * 4, k = Samples.get('bi/kick-909').getChannelData(0), h = Samples.get('bi/hat-909').getChannelData(0), sn = Samples.get('bi/snare-909').getChannelData(0), inp = new AudioBuffer({ length: n, numberOfChannels: 2, sampleRate: SR }), sc = new AudioBuffer({ length: n, numberOfChannels: 2, sampleRate: SR }), L = inp.getChannelData(0), Rr = inp.getChannelData(1), add = (d, s, at, g) => { for (let i = 0; i < s.length && at + i < n; i++) d[at + i] += s[i] * g; };
      for (let e = 0; e < 16; e++) { const at = e * SR / 4; if (at < SR * 3) { if (e % 2 === 0) { add(L, h, at, .25); add(Rr, h, at, .4); } if (e % 4 === 2) { add(L, sn, at, .35); add(Rr, sn, at, .3); } if (e % 4 === 0) { add(L, k, at, .4); add(Rr, k, at, .4); } } if (e % 2 === 0) for (const d of [sc.getChannelData(0), sc.getChannelData(1)]) add(d, k, at, .9); }
      for (let i = 0; i < SR * 3; i++) { const t = i / SR, ch = [220, 277.18, 329.63, 440.5]; let a = 0, z = 0; ch.forEach((f, j) => { for (let m = 1; m < 12; m++) { const v = Math.sin(6.283185 * f * m * t + j) / m; a += v * (j & 1 ? .5 : 1); z += v * (j & 1 ? 1 : .5); } }); const g = .045 * Math.min(1, (3 - t) * 50); L[i] += a * g; Rr[i] += z * g; }
      await save('reference/fx/input.wav', inp); await save('reference/fx/sidechain.wav', sc); const q16 = b => { for (let c = 0; c < 2; c++) { const d = b.getChannelData(c); for (let i = 0; i < d.length; i++) d[i] = Math.max(-1, Math.min(1, Math.round(d[i] * 32767) / 32768)); } }; q16(inp); q16(sc);
      for (const d of reg.EFFECTS.values()) await Promise.all([{ name: 'Default', params: {} }, ...d.presets].map(async (q, i) => {
        const c = new OfflineAudioContext(2, n, SR); await loadWorklets(c); const P = { ...dflt(d), ...q.params }; if (d.id === 'sidechain') P.sc = 1; const f = d.create(c, { params: P, data: structuredClone(q.data || d.data || {}), bpm: () => 120, sample: id => Samples.get(id) }), a = c.createBufferSource(), z = c.createBufferSource(); a.buffer = inp; z.buffer = sc; a.connect(f.input); if (f.sidechain) z.connect(f.sidechain); f.output.connect(c.destination); f.transport?.({ playing: true, time: 0, tick: 0, bpm: 120 }); a.start(0); z.start(0); await save(`reference/fx/${d.id}/${i}.wav`, await c.startRendering());
      }));
    }
    if (what.startsWith('demo')) for (const d of DEMOS) { if (what.includes(':') && d.id !== what.split(':')[1]) continue; st.loadProject(d.build()); await save('reference/demos/' + d.id + '.wav', await RD.render({ project: st.S.project, tail: 2 })); }
  }, what);
  await b.close(); srv.kill(); console.log(what, 'ok');
})().catch(e => { console.error(e); srv?.kill(); process.exit(1); });
