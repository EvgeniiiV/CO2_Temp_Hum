#pragma once

// Wi-Fi setup portal page. Embedded in firmware (not LittleFS) so the portal works
// even with an empty or broken filesystem. %NETWORKS% is replaced at runtime.

static const char PORTAL_HEAD[] PROGMEM = R"HTML(<!doctype html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Настройка Wi-Fi</title>
<style>
:root{--bg:#f4f5f7;--card:#fff;--fg:#1d2330;--mut:#667085;--acc:#2563eb;--bd:#d0d5dd}
@media (prefers-color-scheme:dark){:root{--bg:#111418;--card:#1b2027;--fg:#e6e8eb;--mut:#98a2b3;--acc:#5b8def;--bd:#344054}}
*{box-sizing:border-box}body{margin:0;font:16px/1.4 system-ui,sans-serif;background:var(--bg);color:var(--fg)}
main{max-width:420px;margin:0 auto;padding:16px}
.card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:16px;margin-bottom:12px}
h1{font-size:20px;margin:4px 0 12px}label{display:block;margin:10px 0 4px;color:var(--mut);font-size:14px}
input{width:100%;padding:10px;font-size:16px;border:1px solid var(--bd);border-radius:8px;background:var(--bg);color:var(--fg)}
button{width:100%;margin-top:14px;padding:12px;font-size:16px;border:0;border-radius:8px;background:var(--acc);color:#fff}
ul{list-style:none;padding:0;margin:0}li{padding:10px 4px;border-bottom:1px solid var(--bd);cursor:pointer;display:flex;justify-content:space-between}
li:last-child{border-bottom:0}small{color:var(--mut)}a{color:var(--acc)}
</style></head><body><main>
<h1>Монитор CO2: настройка Wi-Fi</h1>
<div class="card"><b>Сети рядом</b> <small>(нажмите, чтобы выбрать)</small>
<ul>)HTML";

static const char PORTAL_TAIL[] PROGMEM = R"HTML(</ul>
<p><a href="/?rescan=1">Обновить список</a></p></div>
<form class="card" method="post" action="/save">
<label for="s">Имя сети (SSID)</label><input id="s" name="ssid" maxlength="32" required>
<label for="p">Пароль</label><input id="p" name="pass" type="password" maxlength="64">
<button type="submit">Сохранить и подключиться</button>
</form>
<p><small>После сохранения устройство перезагрузится и будет доступно по адресу http://co2.local</small></p>
</main>
<script>
document.querySelectorAll('li[data-ssid]').forEach(function(li){li.onclick=function(){
document.getElementById('s').value=li.dataset.ssid;document.getElementById('p').focus();};});
</script></body></html>)HTML";

static const char PORTAL_SAVED[] PROGMEM = R"HTML(<!doctype html>
<html lang="ru"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Сохранено</title><style>body{font:16px/1.4 system-ui,sans-serif;max-width:420px;margin:0 auto;padding:16px}</style>
</head><body><h1>Сохранено</h1><p>Устройство перезагружается и подключается к сети.
Через минуту откройте <b>http://co2.local</b> (телефон должен быть в той же сети).</p>
<p>Если подключиться не удастся, точка доступа настройки появится снова.</p></body></html>)HTML";
