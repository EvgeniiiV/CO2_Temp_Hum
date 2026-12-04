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

function fmtT(v) { return (Math.round(v * 10) / 10).toFixed(1); }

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
  try { localStorage.setItem('tab', name); } catch (e) { /* private mode */ }
}
document.querySelectorAll('.tabs button').forEach((b) => b.addEventListener('click', () => showTab(b.dataset.tab)));

// ---------------------------------------------------------------- "now" tab

async function refreshNow() {
  try {
    const d = await api('/api/now');
    const card = $('#co2card');
    if (d.co2 !== undefined) {
      $('#co2').textContent = d.co2;
      $('#temp').textContent = d.temp.toFixed(1);
      $('#rh').textContent = d.rh.toFixed(0);
      const [key, text] = co2Level(d.co2, d.co2_levels);
      card.dataset.level = key;
      $('#co2level').textContent = d.warmup ? 'прогрев датчика…' : text;
      const stale = d.age_s > 30;
      const when = d.ts ? fmtTime(d.ts) : d.age_s + ' с назад';
      $('#m-time').textContent = when + (stale ? ' (устарело)' : '');
      $('#m-time').className = stale ? 'err' : '';
    } else {
      card.dataset.level = '';
      $('#co2level').textContent = 'нет данных';
    }
    renderProbeCards(d.probes || []);
    const st = $('#m-sensor');
    st.textContent = (SENSOR_STATUS[d.sensor] || d.sensor) + (d.sensor_error ? ' — ' + d.sensor_error : '');
    st.className = d.sensor === 'ok' ? '' : 'err';
  } catch (e) {
    $('#m-sensor').textContent = 'нет связи с устройством';
    $('#m-sensor').className = 'err';
  }
}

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
    card.querySelector('.p-temp').textContent = p.temp !== undefined ? fmtT(p.temp) : '—';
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

// ---------------------------------------------------------------- start

let initial = 'now';
try { initial = localStorage.getItem('tab') || 'now'; } catch (e) { /* private mode */ }
showTab(document.getElementById('tab-' + initial) ? initial : 'now');
refreshNow();
refreshStatus();
setInterval(() => { if (!document.hidden) refreshNow(); }, NOW_PERIOD_MS);
setInterval(() => { if (!document.hidden) refreshStatus(); }, STATUS_PERIOD_MS);
// live state lines of the probe forms (values the user is editing are left alone)
setInterval(() => { if (!document.hidden && !$('#tab-settings').hidden) loadProbes(false); }, 10000);
document.addEventListener('visibilitychange', () => { if (!document.hidden) { refreshNow(); refreshStatus(); } });
