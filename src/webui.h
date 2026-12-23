// Config page for the Midea <-> Mi Home bridge. Kept as a raw literal so it
// lives in flash and needs no filesystem.
#pragma once

static const char PAGE_HTML[] PROGMEM = R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>美的 ⇄ 米家 桥接</title>
<style>
:root{color-scheme:dark}
body{font:15px/1.55 system-ui,-apple-system,"Segoe UI",sans-serif;margin:0;background:#14161a;color:#e6e8eb}
header{padding:16px 20px;background:#1c1f26;border-bottom:1px solid #2b3038}
h1{font-size:17px;margin:0;font-weight:600}
h2{font-size:14px;margin:22px 0 10px;color:#8fa4c4;font-weight:600;letter-spacing:.03em}
main{padding:18px 20px 60px;max-width:760px}
section{background:#1a1d23;border:1px solid #272c34;border-radius:10px;padding:16px;margin-bottom:16px}
label{display:block;font-size:13px;color:#9aa6b6;margin:10px 0 4px}
input,select{width:100%;box-sizing:border-box;padding:9px 11px;border-radius:7px;border:1px solid #333a45;background:#12141a;color:#e6e8eb;font:inherit}
input:focus,select:focus{outline:none;border-color:#3d7dff}
button{cursor:pointer;font:inherit;padding:9px 16px;border-radius:7px;border:1px solid #3d7dff;background:#3d7dff;color:#fff;font-weight:600}
button.ghost{background:#20242c;border-color:#333a45;color:#cfd6e0;font-weight:500}
.row{display:flex;gap:10px;flex-wrap:wrap;margin-top:14px}
.hint{font-size:12px;color:#727f90;margin-top:6px}
pre{background:#0f1116;border:1px solid #262b33;border-radius:8px;padding:12px;overflow:auto;font-size:12px;max-height:280px;white-space:pre-wrap;word-break:break-all}
.ok{color:#3ddc84}.bad{color:#ff6b6b}.warn{color:#ffc857}
.kv{display:grid;grid-template-columns:150px 1fr;gap:6px 14px;font-size:13px}
.kv div:nth-child(odd){color:#8b98a9}
</style></head><body>
<header><h1>美的空调 ⇄ 米家模组 桥接</h1></header>
<main>
<form method="POST" action="/save">

<section><h2>Wi-Fi</h2>
<label>SSID（2.4GHz）</label><input name="ssid" value="%SSID%" placeholder="<WIFI_SSID>">
<label>密码（留空 = 不修改）</label><input name="pass" type="password" placeholder="已保存则留空">
<div class="hint">连接失败 60 秒后会自动开热点 <b>%APSSID%</b>，连上它访问 192.168.4.1 即可重新配置。</div>
</section>

<section><h2>Home Assistant</h2>
<label>HA 地址</label><input name="ha_url" value="%HAURL%" placeholder="http://192.168.1.1:8123">
<label>Webhook ID %TOKHINT%</label><input name="webhook" value="%WEBHOOK%" placeholder="HA 自动化里的 webhook_id">
<label>美的设备实体前缀</label><input name="prefix" value="%PREFIX%" placeholder="000000000000000">
<div class="hint">用于推导 climate.* / fan.*_fresh_air / switch.* 等实体名。</div>
<label>Webhook 密钥（HA 回调时校验）</label><input name="hook" value="%HOOK%" placeholder="自定义一串随机字符">
</section>

<section><h2>模组</h2>
<label>模组型号</label><input name="model" value="%MODEL%" placeholder="m28 或 c17">
<label>网页登录密码（留空 = 不修改）</label><input name="webpass" type="password" placeholder="已保存则留空">
</section>

<div class="row"><button type="submit">保存并重启</button></div>
</form>

<section><h2>运行状态</h2>
<div class="kv" id="status">加载中…</div>
<div class="row">
<button class="ghost" onclick="act('/test/ha')">测试 HA 连接</button>
<button class="ghost" onclick="act('/test/module')">测试模组</button>
<button class="ghost" onclick="act('/push')">推送全部状态</button>
<button class="ghost" onclick="act('/reboot')">重启</button>
</div>
<pre id="out">（操作结果会显示在这里）</pre>
</section>

<section><h2>固件升级（OTA）</h2>
<form action="/ota" method="POST" enctype="multipart/form-data">
<input type="file" name="firmware" accept=".bin" required>
<div class="row"><button type="submit">上传并升级</button></div>
<div class="hint">选 PlatformIO 生成的 <b>firmware.bin</b>。升级中勿断电，成功后自动重启。</div>
</form>
</section>

<section><h2>串口日志</h2>
<div class="row"><button class="ghost" onclick="loadLog()">刷新日志</button></div>
<pre id="log"></pre>
</section>
</main>
<script>
async function refresh(){
  try{
    const r = await fetch('/status'); const j = await r.json();
    const rows = [
      ['Wi-Fi', j.wifi], ['IP', j.ip], ['信号', j.rssi + ' dBm'],
      ['HA', j.ha], ['模组在线', j.module], ['模组网络', j.net],
      ['模组版本', j.version], ['轮询次数', j.polls], ['可用内存', j.heap]
    ];
    document.getElementById('status').innerHTML =
      rows.map(([k,v]) => '<div>'+k+'</div><div>'+v+'</div>').join('');
  }catch(e){ document.getElementById('status').textContent = '读取失败: '+e; }
}
async function act(path){
  const out = document.getElementById('out'); out.textContent = '请求中…';
  try{ const r = await fetch(path,{method:'POST'}); out.textContent = await r.text(); }
  catch(e){ out.textContent = '失败: '+e; }
  refresh();
}
async function loadLog(){
  const r = await fetch('/log'); document.getElementById('log').textContent = await r.text();
}
refresh(); setInterval(refresh, 4000); loadLog();
</script></body></html>)HTML";
