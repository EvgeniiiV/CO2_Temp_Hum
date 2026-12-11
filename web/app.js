'use strict';

const $ = (sel) => document.querySelector(sel);
const NOW_PERIOD_MS = 5000;
const STATUS_PERIOD_MS = 30000;

// ---------------------------------------------------------------- helpers

function toast(msg, isError) {
  const t = $('#toast');
  t.textContent = msg;
  t.className = 'show' + (isError ? ' error' : '');
  clearTimeout(toast.timer);
  toast.timer = setTimeout(() => { t.className = ''; }, isError ? 5000 : 2500);
}

async function api(path, body) {
  const opt = body === undefined ? {} : {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  };
  const r = await fetch(path, opt);
  let data = null;
  try { data = await r.json(); } catch (e) { /* empty body */ }
  if (r.status === 401) throw new Error('Нужен пароль (пользователь admin)');
  if (!r.ok) throw new Error((data && data.error) || ('Ошибка ' + r.status));
  return data;
}

function fmtDuration(s) {
  const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
  if (d) return d + ' д ' + h + ' ч';
  if (h) return h + ' ч ' + m + ' мин';
  return m + ' мин';
}

function fmtTime(epoch) {
  return new Date(epoch * 1000).toLocaleTimeString('ru-RU');
}

const SENSOR_STATUS = { starting: 'запуск', ok: 'в норме', error: 'ошибка', missing: 'нет связи' };
const LEVELS = [
  ['good', 'хорошо'], ['fair', 'норма'], ['poor', 'душно'], ['bad', 'плохо — проветрите'],
];

function co2Level(v, lv) {
  if (v < lv.good) return LEVELS[0];
  if (v < lv.fair) return LEVELS[1];
  if (v < lv.poor) return LEVELS[2];
  return LEVELS[3];
}

const PROBE_STATUS = { absent: 'не подключён', starting: 'запуск…', ok: 'в норме', error: 'ошибка' };


function probeSubText(p) {
  if (p.status === 'absent') return ['не подключён', false];
  if (p.status === 'error') return ['ошибка' + (p.error ? ': ' + p.error : ''), true];
  if (p.status === 'starting') return ['запуск…', false];
  if (p.alarm === 'high') return ['выше порога', true];
  if (p.alarm === 'low') return ['ниже порога', true];
  if (p.age_s > 30) return ['устарело', true];
  return ['', false];
}

// ---------------------------------------------------------------- tabs

function showTab(name) {
  document.querySelectorAll('.tabs button').forEach((b) => b.setAttribute('aria-selected', b.dataset.tab === name));
  document.querySelectorAll('.tab').forEach((s) => { s.hidden = s.id !== 'tab-' + name; });
  if (name === 'settings') loadSettings();
  if (name === 'charts') loadCharts();
  if (name === 'calib') loadCalib();
  try { localStorage.setItem('tab', name); } catch (e) { /* private mode */ }
}
document.querySelectorAll('.tabs button').forEach((b) => b.addEventListener('click', () => showTab(b.dataset.tab)));

// ---------------------------------------------------------------- "now" tab

async function refreshNow() {
  try {
    const d = await api('/api/now');
    setOnline(true);
    const card = $('#co2card');
    const sensorBad = d.sensor === 'error' || d.sensor === 'missing';
    if (d.co2 !== undefined) {
      $('#co2').textContent = d.co2;
      $('#temp').textContent = d.temp.toFixed(1);
      $('#rh').textContent = d.rh.toFixed(0);
      const stale = d.age_s > 30;
      // old values of a lost sensor stay visible, but greyed out and without the colour level
      const [key, text] = co2Level(d.co2, d.co2_levels);
      card.dataset.level = sensorBad || stale ? '' : key;
      $('#co2level').textContent = sensorBad ? 'датчик CO₂ не отвечает — последнее значение'
        : stale ? 'нет свежих данных' : d.warmup ? 'прогрев датчика…' : text;
      [card, $('#temp').closest('.metric'), $('#rh').closest('.metric')]
        .forEach((c) => c.classList.toggle('stale', sensorBad || stale));
      const when = d.ts ? fmtTime(d.ts) : d.age_s + ' с назад';
      $('#m-time').textContent = when + (stale ? ' (устарело)' : '');
      $('#m-time').className = stale ? 'err' : '';
    } else {
      card.dataset.level = '';
      $('#co2level').textContent = sensorBad ? 'датчик CO₂ не отвечает' : 'нет данных';
    }
    renderProbeCards(d.probes || []);
    const m7 = $('#m-min7');
    if (d.co2_min_7d) {
      const m = d.co2_min_7d;
      m7.textContent = m.value + ' ppm, ' + new Date(m.ts * 1000).toLocaleString('ru-RU',
        { day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit' }) +
        (m.days < 6.9 ? ' (данные за ' + m.days.toFixed(1) + ' сут)' : '');
    } else {
      m7.textContent = 'пока нет данных';
    }
    const st = $('#m-sensor');
    st.textContent = (SENSOR_STATUS[d.sensor] || d.sensor) + (d.sensor_error ? ' — ' + d.sensor_error : '');
    st.className = d.sensor === 'ok' ? '' : 'err';
  } catch (e) {
    setOnline(false);
    $('#m-sensor').textContent = 'нет связи с устройством';
    $('#m-sensor').className = 'err';
  }
}

// Banner while the device does not answer (Wi-Fi lost, rebooting, out of range).
function setOnline(ok) { $('#offline').hidden = ok; }

function renderProbeCards(list) {
  const box = $('#probes');
  list.forEach((p) => {
    let card = box.querySelector('[data-id="' + p.id + '"]');
    if (!card) {
      card = $('#tpl-probe-card').content.firstElementChild.cloneNode(true);
      card.dataset.id = p.id;
      box.appendChild(card);
    }
    card.querySelector('.p-name').textContent = p.name;
    // hundredths: the probe resolves 0.0625 C at 12 bit
    card.querySelector('.p-temp').textContent = p.temp !== undefined ? p.temp.toFixed(2) : '—';
    const [text, bad] = probeSubText(p);
    const sub = card.querySelector('.p-sub');
    sub.textContent = text;
    sub.className = 'p-sub' + (bad ? ' err' : '');
    card.classList.toggle('absent', p.status === 'absent');
    card.dataset.alarm = p.temp !== undefined ? p.alarm : 'none';
  });
}

async function refreshStatus() {
  try {
    const s = await api('/api/status');
    $('#m-wifi').textContent = s.wifi.ssid + ', ' + s.wifi.rssi + ' дБм';
    $('#m-uptime').textContent = fmtDuration(s.uptime_s);
    $('#d-fw').textContent = s.fw;
    $('#d-build').textContent = s.build;
    $('#d-ip').textContent = s.wifi.ip + ' / ' + s.wifi.mac;
    $('#d-heap').textContent = Math.round(s.heap_free / 1024) + ' КБ (минимум ' + Math.round(s.heap_min / 1024) + ' КБ)';
    $('#d-fs').textContent = Math.round(s.fs_used / 1024) + ' из ' + Math.round(s.fs_total / 1024) + ' КБ';
    $('#d-reset').textContent = s.reset_reason;
    const h = s.history;
    if (h) {
      $('#hist-info').textContent = !h.time_valid ? 'Ожидание синхронизации времени — до неё история не записывается.'
        : 'На устройстве: ' + h.files + ' файл(ов), ' + Math.round(h.bytes / 1024) + ' КБ' +
          (h.oldest ? ', с ' + new Date(h.oldest * 1000).toLocaleDateString('ru-RU') : '') +
          (h.write_errors ? '. Ошибок записи: ' + h.write_errors : '') + '. Сохраняется на flash раз в 15 минут.';
    }
  } catch (e) { /* shown by refreshNow */ }
}

// ---------------------------------------------------------------- settings tab

function fillForm(id, values) {
  const f = typeof id === 'string' ? $(id) : id;
  for (const [k, v] of Object.entries(values)) {
    const el = f.elements[k];
    if (!el) continue;
    if (el.type === 'checkbox') el.checked = !!v; else el.value = v;
  }
}

function setTz(tz) {
  const sel = $('#tz-preset');
  const known = [...sel.options].some((o) => o.value === tz);
  sel.value = known ? tz : '';
  $('#tz-custom-wrap').hidden = known;
  $('#f-net').elements.tz.value = tz;
}

async function loadSettings() {
  try {
    const s = await api('/api/settings');
    fillForm('#f-co2', s.co2);
    fillForm('#f-sensor', s);
    fillForm('#f-net', { hostname: s.hostname });
    $('#host-preview').textContent = s.hostname;
    setTz(s.tz);
    fillForm('#f-access', s);
    fillForm('#f-hist', s);
    loadProbes(true);
  } catch (e) {
    toast(e.message, true);
  }
  refreshStatus();
}

// ---------------------------------------------------------------- probes (settings)

function probeInfo(p) {
  const parts = ['GPIO' + p.pin];
  if (p.rom) parts.push('ROM ' + p.rom);
  if (p.raw !== undefined) parts.push('без поправки ' + p.raw.toFixed(2) + ' °C');
  if (p.multiple) parts.push('в гнезде больше одного устройства!');
  if (p.errors) parts.push('ошибок чтения: ' + p.errors);
  return parts.join(' · ');
}

function updateProbeForm(f, p) {
  f.querySelector('.p-title').textContent = 'Гнездо ' + p.id;
  const st = f.querySelector('.p-state');
  st.textContent = '— ' + (PROBE_STATUS[p.status] || p.status) +
    (p.temp !== undefined ? ', ' + p.temp.toFixed(2) + ' °C' : '') + (p.error && p.status !== 'ok' ? ' (' + p.error + ')' : '');
  st.className = 'p-state' + (p.status === 'error' ? ' err' : '');
  f.querySelector('.p-info').textContent = probeInfo(p);
}

async function loadProbes(fillValues) {
  try {
    const d = await api('/api/probes');
    $('#f-pres').elements.probe_resolution.value = d.resolution;
    const box = $('#probe-forms');
    d.probes.forEach((p) => {
      let f = box.querySelector('[data-id="' + p.id + '"]');
      const isNew = !f;
      if (isNew) {
        f = $('#tpl-probe-form').content.firstElementChild.cloneNode(true);
        f.dataset.id = p.id;
        box.appendChild(f);
        onSubmit(f, (el) => {
          const body = {
            name: el.name.value.trim(), offset: +el.offset.value,
            alarm_lo_on: el.alarm_lo_on.checked, alarm_lo: +el.alarm_lo.value,
            alarm_hi_on: el.alarm_hi_on.checked, alarm_hi: +el.alarm_hi.value,
          };
          if (body.alarm_lo_on && body.alarm_hi_on && !(body.alarm_lo < body.alarm_hi)) {
            toast('Нижний порог должен быть меньше верхнего', true);
            return null;
          }
          return body;
        }, null, '/api/probes/' + p.id);
      }
      if (isNew || fillValues) fillForm(f, p);
      updateProbeForm(f, p);
    });
  } catch (e) {
    toast(e.message, true);
  }
}

$('#b-hist-reset').addEventListener('click', async () => {
  if (!confirm('Удалить всю историю измерений с устройства? Это нельзя отменить.')) return;
  try {
    await api('/api/history/reset', {});
    toast('История очищена');
    setTimeout(refreshStatus, 1500);
  } catch (e) { toast(e.message, true); }
});

$('#b-rescan').addEventListener('click', async () => {
  try {
    await api('/api/probes/rescan', {});
    toast('Поиск щупов…');
    setTimeout(() => loadProbes(false), 6000);
  } catch (e) { toast(e.message, true); }
});

$('#tz-preset').addEventListener('change', (e) => {
  const v = e.target.value;
  $('#tz-custom-wrap').hidden = v !== '';
  if (v) $('#f-net').elements.tz.value = v;
});
$('#f-net').elements.hostname.addEventListener('input', (e) => { $('#host-preview').textContent = e.target.value || '…'; });

async function save(body, okMsg, path) {
  try {
    const r = await api(path || '/api/settings', body);
    toast(r.reboot_required ? 'Сохранено. Применится после перезагрузки' : (okMsg || 'Сохранено'));
    return r;
  } catch (e) {
    toast(e.message, true);
    return null;
  }
}

function onSubmit(id, build, okMsg, path) {
  const form = typeof id === 'string' ? $(id) : id;
  form.addEventListener('submit', async (e) => {
    e.preventDefault();
    const btn = e.target.querySelector('button[type="submit"]');
    btn.disabled = true;
    const body = build(e.target.elements);
    if (body) await save(body, okMsg, path);
    btn.disabled = false;
  });
}

onSubmit('#f-co2', (el) => {
  const c = { good: +el.good.value, fair: +el.fair.value, poor: +el.poor.value };
  if (!(c.good < c.fair && c.fair < c.poor)) { toast('Пороги должны идти по возрастанию', true); return null; }
  return { co2: c };
});
onSubmit('#f-sensor', (el) => ({
  temp_offset: +el.temp_offset.value,
  altitude: +el.altitude.value,
  asc: el.asc.checked,
  asc_target: +el.asc_target.value,
}), 'Сохранено, датчик перезапускается');
onSubmit('#f-net', (el) => {
  const tz = $('#tz-preset').value || el.tz.value.trim();
  if (!tz) { toast('Укажите часовой пояс', true); return null; }
  return { hostname: el.hostname.value.trim(), tz };
});
onSubmit('#f-access', (el) => ({ read_public: el.read_public.checked }));
onSubmit('#f-hist', (el) => ({ history_days: +el.history_days.value }));
onSubmit('#f-pres', (el) => ({ probe_resolution: +el.probe_resolution.value }));

$('#f-pass').addEventListener('submit', async (e) => {
  e.preventDefault();
  const el = e.target.elements;
  if (el.new.value !== el.new2.value) { toast('Пароли не совпадают', true); return; }
  try {
    await api('/api/password', { new: el.new.value });
    e.target.reset();
    toast('Пароль изменён. Браузер спросит новый пароль при следующем изменении');
  } catch (err) {
    toast(err.message, true);
  }
});

$('#b-reboot').addEventListener('click', async () => {
  if (!confirm('Перезагрузить устройство?')) return;
  try {
    await api('/api/reboot', {});
    toast('Перезагрузка… страница обновится сама');
    setTimeout(() => location.reload(), 15000);
  } catch (e) { toast(e.message, true); }
});

$('#b-wifi').addEventListener('click', async () => {
  if (!confirm('Устройство перезагрузится в режим настройки Wi-Fi.\n\n' +
               'Подключитесь к сети «CO2-Setup-…» и откройте http://192.168.4.1. ' +
               'Если ничего не ввести, через 5 минут устройство вернётся к текущей сети. Продолжить?')) return;
  try {
    await api('/api/wifi/portal', {});
    toast('Устройство переходит в режим настройки Wi-Fi');
  } catch (e) { toast(e.message, true); }
});

// ---------------------------------------------------------------- charts

const RU_DATE_NAMES = {
  MMMM: ['января', 'февраля', 'марта', 'апреля', 'мая', 'июня', 'июля', 'августа', 'сентября', 'октября',
    'ноября', 'декабря'],
  MMM: ['янв', 'фев', 'мар', 'апр', 'мая', 'июн', 'июл', 'авг', 'сен', 'окт', 'ноя', 'дек'],
  WWWW: ['воскресенье', 'понедельник', 'вторник', 'среда', 'четверг', 'пятница', 'суббота'],
  WWW: ['вс', 'пн', 'вт', 'ср', 'чт', 'пт', 'сб'],
};
const PROBE_COLORS = ['#8b5cf6', '#0891b2', '#db2777', '#65a30d'];
const charts = {};
let chartRange = 86400;
try { chartRange = +localStorage.getItem('range') || 86400; } catch (e) { /* private mode */ }

function cssVar(name) { return getComputedStyle(document.documentElement).getPropertyValue(name).trim(); }

function chartOpts(el, series) {
  const axis = { stroke: cssVar('--muted'), grid: { stroke: cssVar('--border'), width: 1 },
    ticks: { stroke: cssVar('--border'), width: 1 } };
  return {
    width: Math.max(260, el.clientWidth),
    height: 220,
    fmtDate: (tpl) => uPlot.fmtDate(tpl, RU_DATE_NAMES),
    cursor: { sync: { key: 'co2hist' } },
    scales: { x: { time: true } },
    series: [{ label: 'Время' }].concat(series.map((s) => ({
      label: s.label, stroke: s.color, width: 2, spanGaps: false,
      value: (u, v) => (v == null ? '—' : v.toFixed(s.dec)),
    }))),
    axes: [Object.assign({}, axis), Object.assign({ size: 52 }, axis)],
  };
}

function drawChart(id, data, series) {
  const el = $('#' + id);
  if (charts[id]) charts[id].destroy();
  charts[id] = new uPlot(chartOpts(el, series), data, el);
}

// A gap of more than two buckets (device off, sensor missing) becomes a break in the line.
function withGaps(d) {
  const cols = [d.t, d.co2, d.temp, d.rh].concat(d.p);
  const out = cols.map(() => []);
  for (let i = 0; i < d.t.length; i++) {
    if (i && d.t[i] - d.t[i - 1] > 2 * d.step) {
      out[0].push(d.t[i - 1] + d.step);
      for (let k = 1; k < cols.length; k++) out[k].push(null);
    }
    cols.forEach((c, k) => out[k].push(c[i]));
  }
  return out;
}

async function loadCharts() {
  document.querySelectorAll('.periods button').forEach((b) => b.setAttribute('aria-pressed', +b.dataset.range === chartRange));
  $('#csv-link').href = '/api/export.csv?range=' + chartRange;
  const st = $('#ch-status');
  st.textContent = 'Загрузка…';
  try {
    const d = await api('/api/history?range=' + chartRange + '&points=600');
    if (!d.time_valid) { st.textContent = 'Время ещё не синхронизировано, история пока не ведётся.'; return; }
    const cols = withGaps(d);
    const [t, co2, temp, rh] = cols;
    const probeCols = cols.slice(4);
    drawChart('ch-co2', [t, co2], [{ label: 'CO₂', color: cssVar('--accent'), dec: 0 }]);
    const tSeries = [{ label: 'Воздух', color: cssVar('--poor'), dec: 1 }];
    const tData = [t, temp];
    probeCols.forEach((c, i) => {
      if (c.some((v) => v != null)) {
        tSeries.push({ label: d.names[i], color: PROBE_COLORS[i % PROBE_COLORS.length], dec: 2 });
        tData.push(c);
      }
    });
    drawChart('ch-temp', tData, tSeries);
    drawChart('ch-rh', [t, rh], [{ label: 'Влажность', color: '#0ea5e9', dec: 0 }]);
    st.textContent = d.t.length ? '' : 'За этот период данных пока нет: запись идёт раз в минуту.';
  } catch (e) {
    st.textContent = e.message;
  }
}

document.querySelectorAll('.periods button').forEach((b) => b.addEventListener('click', () => {
  chartRange = +b.dataset.range;
  try { localStorage.setItem('range', chartRange); } catch (e) { /* private mode */ }
  loadCharts();
}));

let resizeTimer = 0;
window.addEventListener('resize', () => {
  clearTimeout(resizeTimer);
  resizeTimer = setTimeout(() => {
    Object.keys(charts).forEach((id) => charts[id].setSize({ width: Math.max(260, $('#' + id).clientWidth), height: 220 }));
  }, 150);
});

// ---------------------------------------------------------------- calibration tab

let calData = null;      // last /api/calibration answer
let calWaiting = false;  // a calibration was requested, waiting for its result

const signed = (v) => (v > 0 ? '+' : v < 0 ? '−' : '') + Math.abs(Math.round(v));

function fmtMinSec(s) {
  if (s >= 3600) return fmtDuration(s);
  return Math.floor(s / 60) + ' мин ' + String(s % 60).padStart(2, '0') + ' с';
}

function calWhy(d) {
  switch (d.block) {
    case 'none': return '';
    case 'busy': return 'Калибровка выполняется…';
    case 'sensor': return 'Датчик CO₂ не в норме или прогревается.';
    case 'run': return 'Датчик должен измерять без перерыва ' + Math.round(d.min_run_s / 60) + ' минут: осталось ' +
      fmtMinSec(Math.max(0, d.min_run_s - d.run_s)) + '.';
    case 'samples': return 'Набираются измерения для оценки стабильности: ' + d.stats.n + ' из ' + d.min_samples + '.';
    case 'unstable': return 'Показания меняются: разброс ' + d.stats.std.toFixed(1) + ' ppm, нужно не больше ' +
      d.max_std + ' ppm. Подождите.';
  }
  return d.block;
}

function showCalResult(text, cls) {
  const r = $('#cal-result');
  r.textContent = text;
  r.className = 'cal-result' + (cls ? ' ' + cls : '');
  r.hidden = !text;
}

function drawCalChart(d) {
  const data = [d.t, d.v];
  if (charts['ch-cal']) { charts['ch-cal'].setData(data); return; }
  const el = $('#ch-cal');
  const opts = chartOpts(el, [{ label: 'CO₂', color: cssVar('--accent'), dec: 0 }]);
  opts.cursor = {};  // not synced with the history charts
  opts.scales.x.range = (u, min, max) => {  // always the last 10 minutes
    const end = max == null ? Date.now() / 1000 : max;
    return [end - 600, end];
  };
  // at least ±20 ppm around the middle: the sensor noise of 1..2 ppm must not look like waves
  opts.scales.y = { range: (u, min, max) => {
    if (min == null) return [400, 450];
    const mid = (min + max) / 2, half = Math.max((max - min) / 2 + 5, 20);
    return [Math.floor(mid - half), Math.ceil(mid + half)];
  } };
  charts['ch-cal'] = new uPlot(opts, data, el);
}

async function refreshCalib() {
  let d;
  try {
    d = await api('/api/calibration');
  } catch (e) {
    $('#cal-state').textContent = 'нет связи с устройством';
    $('#cal-card').dataset.level = 'bad';
    if (calWaiting) setTimeout(refreshCalib, 3000);  // the device restarts the sensor, keep asking
    return;
  }
  calData = d;
  $('#cal-co2').textContent = d.co2 !== undefined ? d.co2 : '—';
  const card = $('#cal-card');
  if (d.block === 'none') { card.dataset.level = 'good'; $('#cal-state').textContent = 'показания стабильны — можно калибровать'; }
  else if (d.block === 'busy') { card.dataset.level = 'fair'; $('#cal-state').textContent = 'калибровка…'; }
  else if (d.block === 'sensor') { card.dataset.level = 'bad'; $('#cal-state').textContent = 'датчик не готов'; }
  else { card.dataset.level = 'fair'; $('#cal-state').textContent = 'ожидание стабильных показаний'; }

  $('#cal-run').textContent = d.sensor === 'ok' ? fmtMinSec(d.run_s) : (SENSOR_STATUS[d.sensor] || d.sensor);
  document.querySelectorAll('.cal-win').forEach((e) => { e.textContent = Math.round(d.window_s / 60); });
  const has = d.stats.n > 0;
  $('#cal-mean').textContent = has ? Math.round(d.stats.mean) + ' ppm (' + d.stats.n + ' изм.)' : '—';
  const std = $('#cal-std');
  std.textContent = has ? d.stats.std.toFixed(1) + ' ppm (порог ' + d.max_std + ')' : '—';
  std.className = has && d.stats.std > d.max_std ? 'err' : '';
  $('#b-cal').disabled = !d.ready || calWaiting;
  $('#cal-why').textContent = calWhy(d);
  drawCalChart(d);

  if (calWaiting && d.frc && d.frc.state !== 'pending') {
    calWaiting = false;
    if (d.frc.state === 'ok') {
      showCalResult('Готово: поправка ' + signed(d.frc.correction) + ' ppm (эталон ' + d.frc.target + ' ppm' +
        (d.frc.before ? ', датчик показывал ' + d.frc.before + ' ppm' : '') + ').', 'ok');
    } else {
      showCalResult('Калибровка не удалась: ' + (d.frc.error || 'неизвестная ошибка'), 'err');
    }
    loadCalibLog();
  } else if (calWaiting) {
    setTimeout(refreshCalib, 1500);
  }
}

async function loadCalibLog() {
  try {
    const d = await api('/api/calibration/log');
    const tb = $('#cal-log');
    tb.textContent = '';
    d.entries.forEach((e) => {
      const tr = document.createElement('tr');
      const cells = [
        e.ts ? new Date(e.ts * 1000).toLocaleString('ru-RU',
          { day: 'numeric', month: 'short', year: 'numeric', hour: '2-digit', minute: '2-digit' }) : '—',
        e.target + ' ppm',
        e.before ? e.before + ' ppm' : '—',
      ];
      cells.forEach((c) => { const td = document.createElement('td'); td.textContent = c; tr.appendChild(td); });
      const td = document.createElement('td');
      if (e.error !== undefined) { td.textContent = 'ошибка: ' + e.error; td.className = 'err'; }
      else td.textContent = signed(e.correction) + ' ppm';
      tr.appendChild(td);
      tb.appendChild(tr);
    });
    tb.closest('table').hidden = !d.entries.length;
    $('#cal-log-empty').hidden = d.entries.length > 0;
  } catch (e) { /* the state line shows connection problems */ }
}

async function loadCalib() {
  refreshCalib();
  loadCalibLog();
  try {
    const s = await api('/api/settings');
    fillForm('#f-calset', s);
  } catch (e) { /* shown by refreshCalib */ }
}

$('#f-cal').addEventListener('submit', async (e) => {
  e.preventDefault();
  const target = Math.round(+e.target.elements.target.value);
  if (!(target >= 350 && target <= 2000)) { toast('Эталон: от 350 до 2000 ppm', true); return; }
  const mean = calData && calData.stats.n ? calData.stats.mean : 0;
  const msg = 'Откалибровать датчик CO₂ по эталону ' + target + ' ppm?\n\n' +
    (mean ? 'Сейчас датчик показывает в среднем ' + Math.round(mean) + ' ppm, поправка будет около ' +
      signed(target - mean) + ' ppm.\n\n' : '') +
    'Датчик перезапустится, около 20 секунд показаний не будет.';
  if (!confirm(msg)) return;
  calWaiting = true;
  $('#b-cal').disabled = true;
  showCalResult('Калибровка…', '');
  try {
    await api('/api/calibrate', { target });
    setTimeout(refreshCalib, 1500);
  } catch (err) {
    calWaiting = false;
    showCalResult(err.message, 'err');
    refreshCalib();
  }
});

onSubmit('#f-calset', (el) => ({ cal_window: +el.cal_window.value, cal_max_std: +el.cal_max_std.value }));
$('#f-calset').addEventListener('submit', () => setTimeout(refreshCalib, 500));

// ---------------------------------------------------------------- theme

// Charts take their colours from CSS variables when created: rebuild them for a new theme.
function resetCharts() {
  Object.keys(charts).forEach((id) => { charts[id].destroy(); delete charts[id]; });
  if (!$('#tab-charts').hidden) loadCharts();
  if (!$('#tab-calib').hidden) refreshCalib();
}

(() => {
  const sel = $('#theme');
  try { sel.value = localStorage.getItem('theme') || ''; } catch (e) { /* private mode */ }
  sel.addEventListener('change', () => {
    const t = sel.value;
    if (t) document.documentElement.dataset.theme = t; else delete document.documentElement.dataset.theme;
    try { if (t) localStorage.setItem('theme', t); else localStorage.removeItem('theme'); } catch (e) { /* private mode */ }
    resetCharts();
  });
  const mq = window.matchMedia('(prefers-color-scheme: dark)');
  if (mq.addEventListener) mq.addEventListener('change', () => { if (!sel.value) resetCharts(); });
})();

// ---------------------------------------------------------------- start

let initial = 'now';
try { initial = localStorage.getItem('tab') || 'now'; } catch (e) { /* private mode */ }
showTab(document.getElementById('tab-' + initial) ? initial : 'now');
refreshNow();
refreshStatus();
setInterval(() => { if (!document.hidden) refreshNow(); }, NOW_PERIOD_MS);
setInterval(() => { if (!document.hidden) refreshStatus(); }, STATUS_PERIOD_MS);
setInterval(() => { if (!document.hidden && !$('#tab-charts').hidden) loadCharts(); }, 60000);
setInterval(() => { if (!document.hidden && !$('#tab-calib').hidden && !calWaiting) refreshCalib(); }, NOW_PERIOD_MS);
// live state lines of the probe forms (values the user is editing are left alone)
setInterval(() => { if (!document.hidden && !$('#tab-settings').hidden) loadProbes(false); }, 10000);
document.addEventListener('visibilitychange', () => { if (!document.hidden) { refreshNow(); refreshStatus(); } });
