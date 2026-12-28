const $ = (s) => document.querySelector(s);
const fmt = (n) => n.toLocaleString('en-US');
const ms = (t) => (t < 0.1 ? t.toFixed(3) : t < 10 ? t.toFixed(2) : t.toFixed(1)) + ' ms';
const pad = (n, w = 2) => String(n).padStart(w, '0');

const INPUTS = [
  { id: 'timestamps_day', name: 'Timestamps', long: 'timestamps from one day', bits: 64, show: (k) => new Date(Number(k)).toISOString().slice(0, 23).replace('T', ' ') },
  { id: 'user_ids', name: 'User IDs', long: 'user IDs', bits: 32, show: (k) => 'user ' + k },
  { id: 'ipv4', name: 'IPv4 addresses', long: 'IPv4 addresses', bits: 32, show: (k) => [24n, 16n, 8n, 0n].map((s) => (k >> s) & 255n).join('.') },
  { id: 'uniform32', name: 'Random 32-bit', long: 'random 32-bit keys', bits: 32, show: String },
  { id: 'uniform64', name: 'Random 64-bit', long: 'random 64-bit keys', bits: 64, show: (k) => '0x' + k.toString(16).padStart(16, '0') },
];
const SORTS = ['std::sort', 'Radix sort', 'ATLAS'];

// Median times in ms from results/main.txt: [std::sort, std::stable_sort, LSD radix, ATLAS]
const RESULTS = {"1000":{"uniform32":[0.0246,0.025,0.0028,0.0251],"ipv4":[0.0246,0.0249,0.0051,0.0251],"user_ids":[0.0216,0.0228,0.0081,0.0228],"timestamps_day":[0.0247,0.0251,0.0186,0.0248],"uniform64":[0.0247,0.0251,0.0089,0.0247]},"10000":{"uniform32":[0.3258,0.3565,0.0533,0.0525],"ipv4":[0.3273,0.3393,0.053,0.0393],"user_ids":[0.2528,0.2881,0.0829,0.0316],"timestamps_day":[0.3293,0.3539,0.1591,0.0387],"uniform64":[0.3271,0.34,0.1799,0.181]},"100000":{"uniform32":[4.05,4.49,0.3815,0.3699],"ipv4":[4.07,4.51,0.5758,0.3993],"user_ids":[2.7,3.37,0.8616,0.3268],"timestamps_day":[4.08,4.49,1.62,0.3998],"uniform64":[4.07,4.51,0.9293,0.91]},"1000000":{"uniform32":[48.27,54.9,5.16,4.84],"ipv4":[47.98,54.3,7.03,4.89],"user_ids":[27.63,36.03,9.61,4.44],"timestamps_day":[48.15,55.95,19.01,6.65],"uniform64":[48.44,56.4,13.55,12.2]},"10000000":{"uniform32":[554.6,653.5,63.24,60.79],"ipv4":[532.9,638.3,78.01,57.5],"user_ids":[279.6,392.7,98.08,47.02],"timestamps_day":[569.8,692.5,226.9,97.03],"uniform64":[566.2,692.5,197.7,186.5]}};

let current = 0, sample = null, busy = false;
const worker = new Worker('worker.js');

function lanes(times, scale = Math.max(...times)) {
  return SORTS.map((name, i) => `<div class="lane${i === 2 ? ' atlas' : ''}"><span>${name}</span><div class="track"><i style="width:${(100 * times[i]) / scale}%"></i><b>${times[i] ? ms(times[i]) : ''}</b></div></div>`).join('');
}

/* ---------- key card ---------- */
function drawCard() {
  const { keys, min, range, digit, passes, input } = sample;
  const def = INPUTS[input], W = def.bits;
  const reduces = input === 0;                 // the only input where ATLAS subtracts the minimum
  $('#subtract').hidden = !reduces;
  const subtract = reduces && $('#subtract input').checked;
  const raw = reduces && !subtract;
  const width = raw ? Math.max(...keys.map((k) => k.toString(2).length)) : range;
  const cls = (bit) => (raw ? (bit < width ? 'a' : 's') : bit >= range ? 's' : Math.floor(bit / digit) % 2 ? 'b' : 'a');
  const cols = `style="grid-template-columns:repeat(${W},1fr)"`;

  const rows = keys.map((k) => {
    const v = subtract ? k - min : k;
    let bits = '';
    for (let b = W - 1; b >= 0; b--) bits += `<div class="bit ${cls(b)}${(v >> BigInt(b)) & 1n ? ' on' : ''}"></div>`;
    return `<div class="row"><span>${def.show(k)}</span><div class="bits" ${cols}>${bits}</div></div>`;
  });

  let marks = '';
  if (W > width) marks += `<div class="s" style="grid-column:span ${W - width}">${W - width} bits skipped</div>`;
  if (raw) marks += `<div class="a" style="grid-column:span ${width}">${width} bits in use, before subtracting</div>`;
  else for (let p = Math.ceil(range / digit) - 1; p >= 0; p--) {
    const w = Math.min(digit, range - p * digit);
    marks += `<div class="${p % 2 ? 'b' : 'a'}" style="grid-column:span ${w}">${w > 5 ? 'Pass ' : ''}${p + 1}</div>`;
  }
  $('#card').innerHTML = rows.join('') + `<div class="row marks"><span></span><div class="bits" ${cols}>${marks}</div></div>`;

  $('#summary').textContent = raw
    ? `Written out in full, these timestamps use ${width} bits. Most of the high bits are the same in every key.`
    : range < W
      ? `Each key is stored in ${W} bits, but ATLAS sorts only ${range} of them. That takes ${passes} passes instead of ${W / 8}.`
      : input === 2
        ? 'The addresses use all 32 bits, so ATLAS makes the same 4 passes as radix sort. It saves time by reading the array less often.'
        : `Every bit is random, so there is nothing to skip. ATLAS makes ${passes} passes, the same as radix sort at this size.`;
}

function pick(i) {
  current = i;
  if (busy) return;
  $('#lanes').innerHTML = lanes([0, 0, 0], 1);
  $('#verdict').textContent = "This runs the project's C++ code on your own device, compiled to WebAssembly.";
  $('#go').disabled = true;
  worker.postMessage({ type: 'sample', input: i, n: 100000, seed: 42, rows: 8 });
}

/* ---------- race ---------- */
function setBusy(on) {
  busy = on;
  $('#go').disabled = on; $('#size').disabled = on; $('#inputs').disabled = on;
}
$('#go').onclick = () => {
  setBusy(true);
  $('#lanes').innerHTML = lanes([0, 0, 0], 1);
  $('#verdict').textContent = 'Creating the keys…';
  worker.postMessage({ type: 'race', input: current, n: +$('#size').value, seed: 1 + Math.floor(Math.random() * 1e6) });
};
const compare = (r) => (r >= 1.05 ? `${r.toFixed(1)} times as fast as` : r > 0.95 ? 'about as fast as' : 'slower than');

worker.onmessage = ({ data }) => {
  if (data.type === 'sample') {
    if (data.input !== current) return;
    sample = data; drawCard(); $('#go').disabled = false;
  } else if (data.type === 'progress') {
    $('#verdict').textContent = `Finished round ${data.done} of ${data.total}…`;
  } else if (data.type === 'race') {
    const [std, lsd, atlas] = data.ms;
    $('#lanes').innerHTML = lanes([0, 0, 0], 1);
    requestAnimationFrame(() => document.querySelectorAll('#lanes .lane').forEach((l, i) => {
      l.querySelector('i').style.width = (100 * data.ms[i]) / Math.max(...data.ms) + '%';
      l.querySelector('b').textContent = ms(data.ms[i]);
    }));
    $('#verdict').textContent = `For ${fmt(data.n)} ${INPUTS[data.input].long}, ATLAS was ${compare(std / atlas)} std::sort and ${compare(lsd / atlas)} radix sort. These are medians of 5 rounds, and browser timings vary by device.`;
    setBusy(false);
  } else fail(data.message);
};
function fail(message) {
  setBusy(false); $('#go').disabled = true;
  $('#summary').textContent = `The live demo couldn't run in this browser (${message}). The desktop results below still apply.`;
}
worker.onerror = (e) => fail(e.message || 'worker error');

/* ---------- desktop results ---------- */
function drawResults(n) {
  $('#chart').innerHTML = INPUTS.map((d) => {
    const [std, , lsd, atlas] = RESULTS[n][d.id];
    const times = [std, lsd, atlas], x = (r) => r.toFixed(2) + '×';
    return `<div><h3>${d.name} <span>${x(std / atlas)} vs std::sort</span></h3>${lanes(times)}</div>`;
  }).join('');
  $('#note').textContent = n === '1000'
    ? 'At this size ATLAS falls back to std::stable_sort, so plain radix sort wins on every input.'
    : 'The gain over radix sort is largest on timestamps and user IDs, where most of the bits can be skipped.';
}
const radio = (group, value, label, checked) => `<label><input type="radio" name="${group}" value="${value}"${checked ? ' checked' : ''}><span>${label}</span></label>`;

$('#inputs').insertAdjacentHTML('beforeend', INPUTS.map((d, i) => radio('input', i, d.name, i === 0)).join(''));
$('#inputs').onchange = (e) => pick(+e.target.value);
$('#subtract input').onchange = drawCard;
const sizes = Object.keys(RESULTS);
$('#sizes').insertAdjacentHTML('beforeend', sizes.map((n) => radio('n', n, fmt(+n), n === '10000000')).join(''));
$('#sizes').onchange = (e) => drawResults(e.target.value);
$('#table').innerHTML = ['std::sort', 'radix sort'].map((base, col) =>
  `<tr><th>ATLAS vs ${base}</th>${sizes.map((n) => `<th>${fmt(+n)}</th>`).join('')}</tr>` +
  INPUTS.map((d) => `<tr><td>${d.name}</td>${sizes.map((n) => `<td>${(RESULTS[n][d.id][col * 2] / RESULTS[n][d.id][3]).toFixed(2)}×</td>`).join('')}</tr>`).join('')).join('');
drawResults('10000000');
pick(0);
