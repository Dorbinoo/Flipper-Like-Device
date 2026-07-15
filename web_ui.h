/*
 * web_ui.h  ::  Single-page Flipper-styled dashboard, served from PROGMEM.
 * Self-contained: no external fonts, CDNs, or scripts (the device is an
 * offline access point). All CSS/JS is inline. Talks to the firmware over a
 * WebSocket at ws://<host>/ws using tiny text commands + JSON events.
 */
#pragma once
#include <Arduino.h>

const char INDEX_HTML[] PROGMEM = R"rawhtml(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1">
<title>XIAO Multi-Tool</title>
<style>
  :root{
    --bg:#0b0d10; --panel:#14181d; --panel2:#1b2027; --line:#262d36;
    --fg:#e8eef2; --dim:#8b97a3; --accent:#ff8200; --accent2:#ffb15e;
    --ok:#38d16a; --warn:#ffcc33; --bad:#ff4d4d;
    --mono:ui-monospace,"Cascadia Mono","JetBrains Mono",Menlo,Consolas,monospace;
  }
  *{box-sizing:border-box}
  body{margin:0;background:var(--bg);color:var(--fg);font-family:var(--mono);
       font-size:14px;line-height:1.4;-webkit-font-smoothing:antialiased}
  header{display:flex;align-items:center;gap:10px;padding:12px 16px;
         background:linear-gradient(180deg,#14181d,#0e1114);
         border-bottom:1px solid var(--line);position:sticky;top:0;z-index:10}
  .logo{width:26px;height:26px;border:2px solid var(--accent);border-radius:6px;
        display:grid;place-items:center;color:var(--accent);font-weight:700}
  header h1{font-size:15px;margin:0;letter-spacing:.5px}
  header .sub{color:var(--dim);font-size:11px}
  .link{margin-left:auto;display:flex;align-items:center;gap:8px;font-size:12px;color:var(--dim)}
  .dot{width:9px;height:9px;border-radius:50%;background:var(--bad)}
  .dot.on{background:var(--ok);box-shadow:0 0 8px var(--ok)}
  nav{display:flex;gap:2px;padding:8px 12px;background:var(--panel);
      border-bottom:1px solid var(--line);overflow-x:auto}
  nav button{flex:0 0 auto;background:transparent;border:1px solid transparent;
      color:var(--dim);padding:8px 14px;border-radius:8px;font-family:var(--mono);
      font-size:13px;cursor:pointer;transition:.15s}
  nav button:hover{color:var(--fg)}
  nav button.active{color:#111;background:var(--accent);font-weight:700}
  main{padding:16px;max-width:820px;margin:0 auto}
  .tab{display:none} .tab.active{display:block}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px}
  .card{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:14px}
  .card .k{color:var(--dim);font-size:11px;text-transform:uppercase;letter-spacing:1px}
  .card .v{font-size:24px;font-weight:700;margin-top:4px}
  .card .v small{font-size:13px;color:var(--dim);font-weight:400}
  h2{font-size:13px;color:var(--accent);text-transform:uppercase;letter-spacing:1.5px;
     margin:22px 0 10px;border-left:3px solid var(--accent);padding-left:8px}
  .row{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:12px}
  .btn{background:var(--panel2);border:1px solid var(--line);color:var(--fg);
       padding:9px 16px;border-radius:8px;cursor:pointer;font-family:var(--mono);font-size:13px}
  .btn:hover{border-color:var(--accent);color:var(--accent2)}
  .btn.primary{background:var(--accent);color:#111;border-color:var(--accent);font-weight:700}
  .btn:disabled{opacity:.4;cursor:not-allowed}
  .log{background:#0e1114;border:1px solid var(--line);border-radius:10px;
       padding:10px;min-height:60px;max-height:240px;overflow:auto;font-size:12.5px}
  .log div{padding:3px 0;border-bottom:1px dashed #1d232b;white-space:pre-wrap;word-break:break-all}
  .log .u{color:var(--accent2)} .log .m{color:var(--dim)}
  .pill{display:inline-block;padding:2px 8px;border-radius:20px;font-size:11px;
        border:1px solid var(--line);color:var(--dim)}
  .pill.on{color:var(--ok);border-color:var(--ok)} .pill.off{color:var(--bad);border-color:var(--bad)}
  .spectrum{display:flex;align-items:flex-end;gap:2px;height:140px;background:#0e1114;
            border:1px solid var(--line);border-radius:10px;padding:8px}
  .spectrum .bar{flex:1;background:linear-gradient(180deg,var(--accent),#7a3f00);
                 border-radius:2px 2px 0 0;min-height:2px;transition:height .12s}
  .axis{display:flex;justify-content:space-between;color:var(--dim);font-size:10px;margin-top:4px}
  .note{color:var(--dim);font-size:12px;background:var(--panel2);border:1px dashed var(--line);
        border-radius:10px;padding:12px}
  table{width:100%;border-collapse:collapse;font-size:12.5px}
  td{padding:5px 6px;border-bottom:1px solid var(--line)} td:first-child{color:var(--dim)}
</style>
</head>
<body>
<header>
  <div class="logo">M</div>
  <div><h1>XIAO MULTI-TOOL</h1><div class="sub">ESP32-S3 &middot; research bench</div></div>
  <div class="link"><span id="wsdot" class="dot"></span><span id="wstext">connecting</span></div>
</header>

<nav id="nav">
  <button data-tab="dash" class="active">Dashboard</button>
  <button data-tab="nfc">NFC</button>
  <button data-tab="ir">Infrared</button>
  <button data-tab="rf">Sub-GHz</button>
  <button data-tab="wl">Wireless</button>
  <button data-tab="apps">Apps</button>
  <button data-tab="sys">System</button>
</nav>

<main>
  <!-- DASHBOARD -->
  <section id="dash" class="tab active">
    <div class="grid">
      <div class="card"><div class="k">Temperature</div><div class="v"><span id="d_temp">--</span><small> &deg;C</small></div></div>
      <div class="card"><div class="k">Pressure</div><div class="v"><span id="d_pres">--</span><small> hPa</small></div></div>
      <div class="card"><div class="k">Altitude</div><div class="v"><span id="d_alt">--</span><small> m</small></div></div>
      <div class="card"><div class="k">Sub-GHz RSSI</div><div class="v"><span id="d_rssi">--</span><small> dBm</small></div></div>
      <div class="card"><div class="k">Tags read</div><div class="v" id="d_nfc">0</div></div>
      <div class="card"><div class="k">Uptime</div><div class="v" id="d_up">0<small> s</small></div></div>
    </div>
    <h2>Subsystems</h2>
    <div class="row" id="d_mods"></div>
  </section>

  <!-- NFC -->
  <section id="nfc" class="tab">
    <h2>NFC / RFID reader</h2>
    <p class="note">The reader is always armed. Tap an ISO-14443A tag to the antenna; the UID and a coarse type guess appear below.</p>
    <div class="row"><button class="btn primary" onclick="send('nfc:scan')">Re-arm</button>
      <button class="btn" onclick="clr('nfc_log')">Clear</button></div>
    <div class="log" id="nfc_log"></div>

    <h2>Emulate NDEF tag</h2>
    <p class="note">Presents the board as a read-only NFC Forum Type-4 tag holding an NDEF URI record (a URL by default) for 15s. Tap a phone to the antenna and it reads the URL / pops its tag notification. The APDU exchange is logged below. Reader-dependent &mdash; Android is the most reliable; some iOS versions are pickier about the SELECT/CC sequence. Edit <code>EMU_URL</code> in firmware to change the link.</p>
    <div class="row"><button class="btn primary" id="emu_btn" onclick="send('nfc:emu')">Emulate NDEF tag (15s)</button>
      <button class="btn" onclick="clr('emu_log')">Clear</button></div>
    <div class="log" id="emu_log"></div>

    <h2>Write tag</h2>
    <p class="note">Place the target tag on the antenna first, then Write. Ultralight/NTAG21x uses 4-byte pages; Mifare Classic uses 16-byte blocks and authenticates with the factory-default key (FFFFFFFFFFFF, key A) &mdash; so this only writes tags you've provisioned, not secured cards.</p>
    <div class="row">
      <select class="btn" id="wr_type">
        <option value="U">Ultralight / NTAG21x (page)</option>
        <option value="C">Mifare Classic (block, default key)</option>
      </select>
    </div>
    <div class="row">
      <input class="btn" id="wr_addr" type="number" min="0" max="255" value="4" style="width:90px" placeholder="page/block">
      <input class="btn" id="wr_data" type="text" style="flex:1;min-width:160px" placeholder="hex bytes, e.g. DEADBEEF">
      <button class="btn primary" onclick="writeTag()">Write</button>
    </div>
    <div class="log" id="write_log"></div>
  </section>

  <!-- IR -->
  <section id="ir" class="tab">
    <h2>Infrared receiver</h2>
    <p class="note">Fire any remote at the HX1838. Decoded protocol, value and bit length are logged. Replay uses the IR-LED driver: known protocols replay via their decoder, unrecognized remotes fall back to the raw timing capture at 38kHz.</p>
    <div class="row"><button class="btn" onclick="clr('ir_log')">Clear</button>
      <button class="btn primary" id="ir_replay_btn" onclick="sendIrReplay()" disabled>Replay last &#9210;</button>
      <input class="btn" id="ir_repeat" type="number" min="0" max="20" value="2" style="width:70px" title="extra repeat frames (NEC ditto etc.) -- raise if a stubborn A/C ignores a single press">
      <span style="color:var(--dim);font-size:11px;align-self:center">repeats</span></div>
    <div class="card" style="margin-bottom:12px"><div class="k">Last captured frame</div>
      <div class="v" style="font-size:16px" id="ir_last">&mdash;</div></div>
    <div class="log" id="ir_log"></div>

    <h2>Send manually</h2>
    <p class="note">Pick a protocol, then either choose a built-in preset or type a hex value + bit length, and transmit. Verified presets cover the common NEC remote kit (Elegoo/Keyes 17-key) and typical LG / Samsung / Sony TVs. <b>Sceptre TVs use the Sony SIRC protocol</b> &mdash; select <b>SONY</b> and the 12-bit TV presets (power / volume / channel / mute / digits) are your Sceptre codes; the Input/Source button is usually not covered by generic Sony codes, so capture that one from the real Sceptre remote (below). Other protocols set the correct default bit length but expect a captured or looked-up value &mdash; their on-air encoding (toggle/address bits) is device-specific, so no canned code is offered. IR codes vary by brand, model and region: test against gear you own, and capture from the real remote if a preset doesn't respond.</p>
    <div class="row">
      <select class="btn" id="ir_proto" onchange="fillIrPresets()">
        <option>NEC</option><option>SONY</option><option>RC5</option><option>RC6</option>
        <option>SAMSUNG</option><option>LG</option><option>PANASONIC</option><option>JVC</option>
        <option>SHARP</option><option>DENON</option><option>WHYNTER</option><option>DISH</option>
        <option>RCMM</option><option>SANYO</option><option>MITSUBISHI</option>
      </select>
      <select class="btn" id="ir_preset" onchange="applyIrPreset()" style="max-width:240px"><option value="">&mdash; preset &mdash;</option></select>
      <input class="btn" id="ir_hex" type="text" style="width:140px" placeholder="hex value, e.g. 20DF10EF">
      <input class="btn" id="ir_bits" type="number" style="width:90px" value="32" placeholder="bits">
      <button class="btn primary" onclick="sendIrManual()">Send</button>
    </div>

    <h2>Build library from captures</h2>
    <p class="note">The reliable way to add any brand: fire the real remote at the HX1838 so it decodes (watch the log above), then save that exact frame as a named preset. A captured code is correct by construction for that specific set &mdash; better than any database. Saved presets appear starred in the preset dropdown and persist in this browser. <b>RC5/RC6 (Philips) note:</b> a replayed capture repeats the same toggle bit, so a TV may read repeats as a held key &mdash; fine for discrete tests, but true per-press toggling needs the firmware encode path (ask me to add it).</p>
    <div class="row">
      <input class="btn" id="ir_save_name" type="text" style="flex:1;min-width:160px" placeholder="name this capture, e.g. Sony TV Power">
      <button class="btn primary" id="ir_save_btn" onclick="saveIrPreset()" disabled>Save last capture</button>
    </div>
    <div id="ir_user_presets"></div>
  </section>

  <!-- SUB-GHZ -->
  <section id="rf" class="tab">
    <h2>Radio configuration</h2>
    <p class="note">Tune the CC1101 live. Frequency, modulation, data rate, RX bandwidth and TX power apply to every RX/TX action below. Defaults (433.92 MHz, ASK/OOK, 4.8 kBaud, 200 kHz BW) suit the cheap fixed-code gear most people test. <b>Transmit only on ISM bands into devices you own or are authorized to test.</b></p>
    <div class="row">
      <span style="align-self:center;color:var(--dim);font-size:11px">Freq MHz</span>
      <input class="btn" id="rf_freq" type="number" step="0.01" value="433.92" style="width:110px">
      <button class="btn" onclick="setBand(315)">315</button>
      <button class="btn" onclick="setBand(433.92)">433.9</button>
      <button class="btn" onclick="setBand(868.35)">868</button>
      <button class="btn" onclick="setBand(915)">915</button>
    </div>
    <div class="row">
      <select class="btn" id="rf_mod" title="modulation">
        <option value="2">ASK/OOK</option><option value="0">2-FSK</option>
        <option value="1">GFSK</option><option value="3">4-FSK</option><option value="4">MSK</option>
      </select>
      <input class="btn" id="rf_drate" type="number" step="0.1" value="4.8" style="width:90px" title="data rate kBaud">
      <span style="align-self:center;color:var(--dim);font-size:11px">kBaud</span>
      <input class="btn" id="rf_bw" type="number" value="200" style="width:80px" title="RX bandwidth kHz">
      <span style="align-self:center;color:var(--dim);font-size:11px">kHz BW</span>
    </div>
    <div class="row">
      <select class="btn" id="rf_txpower" title="TX power dBm">
        <option value="10">+10 dBm</option><option value="7">+7</option><option value="5">+5</option>
        <option value="0">0</option><option value="-10">-10</option><option value="-20">-20</option><option value="-30">-30</option>
      </select>
      <input class="btn" id="rf_repeat" type="number" min="1" max="30" value="8" style="width:70px" title="repeat transmits">
      <span style="align-self:center;color:var(--dim);font-size:11px">repeats</span>
      <button class="btn primary" onclick="applyRfCfg()">Apply config</button>
      <span id="rf_cfg_status" style="align-self:center;color:var(--ok);font-size:11px"></span>
    </div>

    <div class="grid" style="margin:12px 0">
      <div class="card"><div class="k">Live RSSI @ <span id="rf_freq_live">433.92</span></div><div class="v"><span id="rf_rssi">--</span><small> dBm</small></div></div>
      <div class="card"><div class="k">MARCSTATE</div><div class="v" style="font-size:16px" id="rf_marc">--</div></div>
    </div>

    <h2>Frequency analyzer</h2>
    <p class="note">Scans the common ISM channels (300&ndash;915 MHz) and reports the strongest. Hold a transmitter near the antenna and its channel spikes. This is a coarse "which frequency is this remote on" tool, not a live spectrum analyzer.</p>
    <div class="row"><button class="btn primary" id="rf_analyze_btn" onclick="send('rf:analyze')">Analyze bands</button>
      <span id="rf_analyze_peak" style="align-self:center;color:var(--accent2);font-size:12px"></span></div>
    <div class="spectrum" id="rf_analyze_spec" style="height:120px"></div>

    <h2>RSSI sweep (433 band)</h2>
    <div class="row"><button class="btn primary" onclick="send('rf:sweep')" id="rf_btn">Run RSSI sweep</button></div>
    <div class="spectrum" id="rf_spec"></div>
    <div class="axis"><span>433.05</span><span>MHz</span><span>434.79</span></div>

    <h2>Fixed-code capture &amp; replay</h2>
    <p class="note">Decoded OOK via RCSwitch. <b>Capture</b> opens a 10s listening window; press your remote near the antenna. Works on static-code gear (RF outlets, doorbells, old gates) &mdash; rolling-code fobs/garage openers are immune to replay by design. <b>Own/authorized devices only.</b></p>
    <div class="row">
      <button class="btn primary" id="cap_btn" onclick="send('rf:capture')">Capture (10s)</button>
      <button class="btn" id="replay_btn" onclick="send('rf:replay')" disabled>Replay last code</button>
    </div>
    <div class="card" style="margin-bottom:12px"><div class="k">Last captured code</div>
      <div class="v" style="font-size:16px" id="rf_last">&mdash;</div></div>
    <div class="row">
      <input class="btn" id="rf_save_label" type="text" style="flex:1;min-width:140px" placeholder="label, e.g. garage remote">
      <button class="btn" onclick="saveRfCode()">Save last capture</button>
    </div>

    <h2>Raw capture &amp; replay</h2>
    <p class="note">For OOK bursts RCSwitch can't decode. <b>Raw capture</b> records the exact on/off envelope (edge timings) at the current frequency/modulation, and <b>Raw replay</b> re-emits it bit-for-bit &times; the repeat count. Handles non-standard fixed-code signals the decoder misses &mdash; but not rolling/encrypted ones (replaying those does nothing). Set the right frequency above first.</p>
    <div class="row">
      <button class="btn primary" id="rawcap_btn" onclick="send('rf:rawcapture')">Raw capture (10s)</button>
      <button class="btn" id="rawreplay_btn" onclick="send('rf:rawreplay')" disabled>Raw replay</button>
      <span id="rf_raw_status" style="align-self:center;color:var(--dim);font-size:12px"></span>
    </div>

    <h2>Saved codes</h2>
    <p class="note">Up to 8 slots. Send re-transmits that exact fixed code; nothing here is auto-populated from someone else's gear.</p>
    <div id="rf_saved_list" class="log" style="min-height:20px"></div>

    <h2>Send manually</h2>
    <p class="note">Transmit an arbitrary fixed code with no capture step &mdash; once you know a device's protocol/pulse/value (datasheet or a capture you made on other gear).</p>
    <div class="row">
      <input class="btn" id="rf_m_proto" type="number" style="width:80px" value="1" placeholder="protocol #">
      <input class="btn" id="rf_m_pulse" type="number" style="width:100px" value="350" placeholder="pulse (&micro;s)">
      <input class="btn" id="rf_m_bits" type="number" style="width:80px" value="24" placeholder="bits">
      <input class="btn" id="rf_m_hex" type="text" style="flex:1;min-width:120px" placeholder="hex value">
      <button class="btn primary" onclick="sendRfManual()">Send</button>
    </div>
  </section>


  <!-- WIRELESS -->
  <section id="wl" class="tab">
    <h2>WiFi scanner</h2>
    <p class="note">Passive scan of nearby access points &mdash; SSID, signal, channel, and encryption. This only lists what's broadcasting (the same thing any phone's WiFi list shows). No deauth, no capture, no attacks. The AP stays up during the scan, though your connection may blip for a second as the radio hops channels.</p>
    <div class="row"><button class="btn primary" id="wifi_btn" onclick="send('wifi:scan')">Scan WiFi</button>
      <span id="wifi_status" style="align-self:center;color:var(--dim);font-size:12px"></span></div>
    <div id="wifi_list" class="log" style="min-height:20px;max-height:300px"></div>

    <h2>Bluetooth (BLE) scanner</h2>
    <p class="note">Passive scan of nearby BLE advertisements &mdash; address, name, and signal. ESP32-S3 does BLE, not Classic Bluetooth. Scanning briefly shares the radio with WiFi, so expect a ~3s pause. If the device gets unstable, BLE can be compiled out (one line in the firmware).</p>
    <div class="row"><button class="btn primary" id="ble_btn" onclick="send('ble:scan')">Scan BLE (3s)</button>
      <span id="ble_status" style="align-self:center;color:var(--dim);font-size:12px"></span></div>
    <div id="ble_list" class="log" style="min-height:20px;max-height:300px"></div>
  </section>

  <!-- APPS -->
  <section id="apps" class="tab">
    <h2>Snake</h2>
    <p class="note">Runs on the OLED; control it from here. The little screen is the game, your phone is the controller. Eat the block, don't hit the wall or yourself.</p>
    <div class="row">
      <button class="btn primary" onclick="send('snake:start')">Start / Restart</button>
      <button class="btn" onclick="send('snake:stop')">Stop</button>
      <span style="align-self:center">Score: <b id="snake_score">0</b></span>
    </div>
    <div style="max-width:220px;margin:8px auto;text-align:center">
      <button class="btn" style="width:60px" onclick="send('snake:up')">&#9650;</button><br>
      <button class="btn" style="width:60px" onclick="send('snake:left')">&#9664;</button>
      <button class="btn" style="width:60px" onclick="send('snake:down')">&#9660;</button>
      <button class="btn" style="width:60px" onclick="send('snake:right')">&#9654;</button>
    </div>
    <p class="note" style="text-align:center">Tip: arrow keys work too when this tab is open.</p>

    <h2>Clock (RTC)</h2>
    <p class="note">Reads the onboard PCF8563 real-time clock. Set it from your device's time, and it keeps time on its own (battery-backed if a coin cell is fitted).</p>
    <div class="row">
      <div class="card" style="flex:1"><div class="k">RTC time</div><div class="v" id="rtc_time">--:--:--</div></div>
    </div>
    <div class="row">
      <button class="btn primary" onclick="setRtcNow()">Set to my time</button>
      <button class="btn" onclick="send('rtc:read')">Refresh</button>
      <span id="rtc_status" style="align-self:center;color:var(--dim);font-size:12px"></span>
    </div>
  </section>

  <!-- SYSTEM -->
  <section id="sys" class="tab">
    <h2>System</h2>
    <div class="card" style="margin-bottom:12px">
      <table>
        <tr><td>Access point</td><td id="s_ap">--</td></tr>
        <tr><td>Clients</td><td id="s_cli">--</td></tr>
        <tr><td>Free heap</td><td id="s_heap">--</td></tr>
        <tr><td>PSRAM free</td><td id="s_psram">--</td></tr>
      </table>
    </div>
    <div class="row"><button class="btn primary" onclick="send('sys:scan')">I&sup2;C bus scan</button>
      <button class="btn" onclick="clr('sys_log')">Clear</button></div>
    <div class="log" id="sys_log"></div>
  </section>
</main>

<script>
// ---- tab switching -------------------------------------------------------
document.querySelectorAll('#nav button').forEach(b=>b.onclick=()=>{
  document.querySelectorAll('#nav button').forEach(x=>x.classList.remove('active'));
  document.querySelectorAll('.tab').forEach(x=>x.classList.remove('active'));
  b.classList.add('active');
  document.getElementById(b.dataset.tab).classList.add('active');
});

// ---- websocket with auto-reconnect --------------------------------------
let ws, connected=false;
function wsURL(){return 'ws://'+location.host+'/ws';}
function connect(){
  ws=new WebSocket(wsURL());
  ws.onopen =()=>{setLink(true); send('sys:hello');};
  ws.onclose=()=>{setLink(false); setTimeout(connect,1500);};
  ws.onerror=()=>ws.close();
  ws.onmessage=e=>{ try{onMsg(JSON.parse(e.data));}catch(_){} };
}
function setLink(on){connected=on;
  document.getElementById('wsdot').className='dot'+(on?' on':'');
  document.getElementById('wstext').textContent=on?'live':'reconnecting';}
function send(cmd){ if(connected) ws.send(cmd); }
function clr(id){ document.getElementById(id).innerHTML=''; }
function logLine(id,html){const l=document.getElementById(id);
  const d=document.createElement('div');d.innerHTML=html;l.prepend(d);
  while(l.children.length>80) l.removeChild(l.lastChild);}
function ts(){return new Date().toLocaleTimeString();}

// ---- inbound message router ---------------------------------------------
function onMsg(m){
  switch(m.t){
    case 'tele':
      set('d_temp',m.temp); set('d_pres',m.pres); set('d_alt',m.alt);
      set('d_rssi',m.rssi); set('rf_rssi',m.rssi); set('d_nfc',m.nfc);
      set('d_up',m.up); set('rf_marc',m.marc);
      set('s_cli',m.cli); set('s_heap',(m.heap/1024).toFixed(1)+' KB');
      set('s_psram',(m.psram/1024).toFixed(1)+' KB'); set('s_ap',m.ap);
      if(m.rfcode){ document.getElementById('replay_btn').disabled=false; }
      if(m.freq!==undefined) set('rf_freq_live', m.freq);
      if(m.rawlen>0){ const rb=document.getElementById('rawreplay_btn'); if(rb) rb.disabled=false; }
      setCapBtn(!!m.cap);
      renderMods(m.mods); break;
    case 'nfc':
      set('d_nfc',m.count);
      logLine('nfc_log','<span class="m">'+ts()+'</span>  UID <span class="u">'+m.uid+
              '</span>  ('+m.len+'B)  ~'+m.kind); break;
    case 'emu':
      logLine('emu_log','<span class="m">'+ts()+'</span>  '+(m.dir==='rx'?'&larr; reader':'&rarr; tag')+
              '  <span class="u">'+m.apdu+'</span>'); break;
    case 'nfcwrite':
      logLine('write_log','<span class="m">'+ts()+'</span>  '+(m.ok?'<span style="color:var(--ok)">OK</span> ':'<span style="color:var(--bad)">FAIL</span> ')+m.msg); break;
    case 'rfcode':
      document.getElementById('rf_last').textContent='0x'+m.value+'  ('+m.bits+'b, proto '+m.proto+')';
      document.getElementById('replay_btn').disabled=false; break;
    case 'ir':
      document.getElementById('ir_last').textContent=m.proto+'  0x'+m.value+'  ('+m.bits+'b)';
      logLine('ir_log','<span class="m">'+ts()+'</span>  '+m.proto+
              '  0x<span class="u">'+m.value+'</span>  '+m.bits+' bits'); 
      if(m.ircode){
        document.getElementById('ir_replay_btn').disabled=false;
        const vhex=(''+m.value).replace(/^0x/i,'').toUpperCase();
        const pn=normProto(m.proto);
        // eligible to save only if it's a real decode: known proto, has bits,
        // and not an all-F NEC/RC repeat frame.
        if(pn && (+m.bits)>0 && !/^F+$/.test(vhex)){
          lastIrCapture={proto:pn, value:vhex, bits:(+m.bits)};
          const sb=document.getElementById('ir_save_btn'); if(sb) sb.disabled=false;
        }
      }
      break;
    case 'sweep': renderSweep(m.rssi,m.min,m.max); break;
    case 'rfsaved': renderRfSaved(m.list); break;
    case 'analyze': renderAnalyze(m.list, m.peakF, m.peakR); break;
    case 'cccfg':
      document.getElementById('rf_cfg_status').textContent='applied '+m.freq+' MHz';
      set('rf_freq_live', m.freq);
      setTimeout(()=>{document.getElementById('rf_cfg_status').textContent='';}, 2500);
      break;
    case 'rawcap':
      document.getElementById('rf_raw_status').textContent = m.edges+' edges captured';
      document.getElementById('rawreplay_btn').disabled = (m.edges<1);
      document.getElementById('rawcap_btn').disabled=false;
      document.getElementById('rawcap_btn').textContent='Raw capture (10s)';
      break;
    case 'wifi': renderWifi(m.list); break;
    case 'ble':  renderBle(m.list); break;
    case 'snake':
      set('snake_score', m.dead ? (m.score+'  (game over)') : m.score);
      break;
    case 'rtc':
      if(m.ok){ const pad=n=>String(n).padStart(2,'0');
        set('rtc_time', pad(m.h)+':'+pad(m.m)+':'+pad(m.s)); }
      else set('rtc_time','no RTC');
      break;
    case 'i2c':
      clr('sys_log');
      m.list.forEach(x=>logLine('sys_log','0x'+x.a+'  <span class="m">'+x.name+'</span>')); break;
    case 'ack':
      if(m.for==='nfc') logLine('nfc_log','<span class="m">'+ts()+' reader armed</span>');
      else if(m.for==='emu'){ document.getElementById('emu_btn').disabled=true;
        logLine('emu_log','<span class="m">'+ts()+' emulation started (15s) -- tap a phone</span>'); }
      else if(m.for==='emuend'){ document.getElementById('emu_btn').disabled=false;
        logLine('emu_log','<span class="m">'+ts()+' emulation ended, reader resumed</span>'); }
      else if(m.for==='emufail') logLine('emu_log','<span class="m">'+ts()+' PN532 not ready</span>');
      else if(m.for==='capon')  setCapBtn(true);
      else if(m.for==='capoff') setCapBtn(false);
      else if(m.for==='rawon'){ const b=document.getElementById('rawcap_btn'); b.disabled=true; b.textContent='Listening (10s)...'; document.getElementById('rf_raw_status').textContent='capturing...'; }
      else if(m.for==='rawreplay') logLine('sys_log','<span class="m">'+ts()+' raw RF replayed</span>');
      else if(m.for==='rawreplayfail') alert('No raw capture yet, or radio not ready.');
      else if(m.for==='analyzefail') alert('Analyzer busy or radio not ready.');
      else if(m.for==='replay') logLine('sys_log','<span class="m">'+ts()+' replay sent</span>');
      else if(m.for==='replayfail') alert('No code captured yet, or radio not ready.');
      else if(m.for==='irreplay') logLine('ir_log','<span class="m">'+ts()+' IR replay sent</span>');
      else if(m.for==='irreplayfail') alert('No IR frame captured yet.');
      else if(m.for==='irsend') logLine('ir_log','<span class="m">'+ts()+' manual IR sent</span>');
      else if(m.for==='irsendfail') alert('Unrecognized protocol name.');
      else if(m.for==='rfsavefail') alert('No captured code to save yet.');
      else if(m.for==='rfsavefull') alert('Saved-code bank is full (8 max) -- delete one first.');
      else if(m.for==='wifion'){ const b=document.getElementById('wifi_btn'); b.disabled=true; b.textContent='Scanning...'; document.getElementById('wifi_status').textContent='scanning'; }
      else if(m.for==='bleon'){ const b=document.getElementById('ble_btn'); b.disabled=true; b.textContent='Scanning...'; document.getElementById('ble_status').textContent='scanning (~3s)'; }
      break;
  }
}

function setCapBtn(active){
  const b=document.getElementById('cap_btn'); if(!b) return;
  b.disabled=active; b.textContent=active?'Listening (10s)...':'Capture (10s)';
}
function writeTag(){
  const type = document.getElementById('wr_type').value;
  const addr = document.getElementById('wr_addr').value;
  const data = document.getElementById('wr_data').value.trim().replace(/\s+/g,'');
  if(!/^[0-9A-Fa-f]+$/.test(data) || data.length%2!==0){
    alert('Enter an even number of hex digits, e.g. DEADBEEF'); return;
  }
  send('nfc:write:'+type+':'+addr+':'+data.toUpperCase());
}
function set(id,v){const e=document.getElementById(id); if(e) e.textContent=v;}
function renderMods(mods){
  const box=document.getElementById('d_mods'); if(!mods) return; box.innerHTML='';
  const names={bmp:'BMP280',nfc:'PN532',ir:'IR RX',cc:'CC1101',oled:'OLED'};
  for(const k in names){const on=mods[k];
    box.insertAdjacentHTML('beforeend',
      '<span class="pill '+(on?'on':'off')+'">'+names[k]+' '+(on?'&#9679;':'&#9711;')+'</span>');}
}
function renderSweep(arr,mn,mx){
  const box=document.getElementById('rf_spec'); box.innerHTML='';
  const lo=mn-2, hi=mx+2, span=Math.max(1,hi-lo);
  arr.forEach(v=>{const h=Math.round((v-lo)/span*100);
    box.insertAdjacentHTML('beforeend','<div class="bar" style="height:'+
      Math.max(2,Math.min(100,h))+'%" title="'+v+' dBm"></div>');});
}

// ---- IR preset code library ---------------------------------------------
// Each protocol carries a default bit length. Protocols with a verified,
// representation-correct code set (IRremoteESP8266 MSB-first hex) also carry
// a `codes` list; the rest set bits only and expect a captured/looked-up value.
// Values are hex strings without the 0x prefix.
const IR_PRESETS = {
  NEC: { bits:32, codes:[
    {n:"Kit CH-",  v:"FFA25D"}, {n:"Kit CH",   v:"FF629D"}, {n:"Kit CH+", v:"FFE21D"},
    {n:"Kit Prev", v:"FF22DD"}, {n:"Kit Next", v:"FF02FD"}, {n:"Kit Play/Pause", v:"FFC23D"},
    {n:"Kit Vol-", v:"FFE01F"}, {n:"Kit Vol+", v:"FFA857"}, {n:"Kit EQ",   v:"FF906F"},
    {n:"Kit 0",    v:"FF6897"}, {n:"Kit 100+", v:"FF9867"}, {n:"Kit 200+",v:"FFB04F"},
    {n:"Kit 1",    v:"FF30CF"}, {n:"Kit 2",    v:"FF18E7"}, {n:"Kit 3",   v:"FF7A85"},
    {n:"Kit 4",    v:"FF10EF"}, {n:"Kit 5",    v:"FF38C7"}, {n:"Kit 6",   v:"FF5AA5"},
    {n:"Kit 7",    v:"FF42BD"}, {n:"Kit 8",    v:"FF4AB5"}, {n:"Kit 9",   v:"FF52AD"}
  ]},
  LG: { bits:32, codes:[
    {n:"TV Power", v:"20DF10EF"}, {n:"TV Vol+",  v:"20DF40BF"}, {n:"TV Vol-", v:"20DFC03F"},
    {n:"TV Ch+",   v:"20DF00FF"}, {n:"TV Ch-",   v:"20DF807F"}, {n:"TV Mute", v:"20DF906F"},
    {n:"TV Input", v:"20DFD02F"}, {n:"TV Menu",  v:"20DFC23D"}
  ]},
  SAMSUNG: { bits:32, codes:[
    {n:"TV Power", v:"E0E040BF"}, {n:"TV Vol+",  v:"E0E0E01F"}, {n:"TV Vol-",  v:"E0E0D02F"},
    {n:"TV Ch+",   v:"E0E048B7"}, {n:"TV Ch-",   v:"E0E008F7"}, {n:"TV Mute",  v:"E0E0F00F"},
    {n:"TV Source",v:"E0E0807F"}, {n:"TV Menu",  v:"E0E058A7"}, {n:"TV Enter", v:"E0E016E9"},
    {n:"TV Return",v:"E0E01AE5"}, {n:"TV Exit",  v:"E0E0B44B"}, {n:"TV Up",    v:"E0E006F9"},
    {n:"TV Down",  v:"E0E08679"}, {n:"TV Left",  v:"E0E0A659"}, {n:"TV Right", v:"E0E046B9"}
  ]},
  SONY: { bits:12, codes:[
    {n:"TV Power", v:"A90"}, {n:"TV Vol+", v:"490"}, {n:"TV Vol-", v:"C90"},
    {n:"TV Ch+",   v:"090"}, {n:"TV Ch-",  v:"890"}, {n:"TV Mute", v:"290"}, {n:"TV Input", v:"A50"},
    {n:"TV 1", v:"010"}, {n:"TV 2", v:"810"}, {n:"TV 3", v:"410"}, {n:"TV 4", v:"C10"}, {n:"TV 5", v:"210"},
    {n:"TV 6", v:"A10"}, {n:"TV 7", v:"610"}, {n:"TV 8", v:"E10"}, {n:"TV 9", v:"110"}, {n:"TV 0", v:"910"}
  ]},
  // bit-length only (no verified canned codes -- capture or look up the value)
  RC5:{bits:13,codes:[]}, RC6:{bits:20,codes:[]}, PANASONIC:{bits:48,codes:[]},
  JVC:{bits:16,codes:[]}, SHARP:{bits:15,codes:[]}, DENON:{bits:15,codes:[]},
  WHYNTER:{bits:32,codes:[]}, DISH:{bits:16,codes:[]}, RCMM:{bits:24,codes:[]},
  SANYO:{bits:42,codes:[]}, MITSUBISHI:{bits:16,codes:[]}
};

// Last decoded capture, eligible to be saved as a preset (set in case 'ir').
var lastIrCapture = null;

// Normalize a received protocol name to what strToDecodeType() accepts:
// strip the "_LIKE" suffix and whitespace, uppercase.
function normProto(p){
  if(!p) return '';
  return p.toUpperCase().replace(/_LIKE$/,'').replace(/\s+/g,'');
}

// --- user presets, persisted per-protocol in this browser's localStorage ---
function upKey(p){ return 'irpreset:'+p; }
function getUP(p){ try{ return JSON.parse(localStorage.getItem(upKey(p))||'[]'); }catch(e){ return []; } }
function setUP(p,a){ try{ localStorage.setItem(upKey(p), JSON.stringify(a)); }catch(e){ alert('Could not save (browser storage blocked).'); } }

function saveIrPreset(){
  if(!lastIrCapture){ alert('No decoded capture yet. Fire the real remote at the HX1838 first.'); return; }
  const p = lastIrCapture.proto;
  const name = (document.getElementById('ir_save_name').value||'').trim()
             || (p+' 0x'+lastIrCapture.value);
  const arr = getUP(p); arr.push({n:name, v:lastIrCapture.value, b:lastIrCapture.bits}); setUP(p, arr);
  // jump the protocol dropdown to the captured protocol if it's a listed option
  const protoSel=document.getElementById('ir_proto');
  for(let i=0;i<protoSel.options.length;i++){ if(protoSel.options[i].text===p){ protoSel.selectedIndex=i; break; } }
  document.getElementById('ir_save_name').value='';
  fillIrPresets();
}
function deleteUP(p, idx){ const a=getUP(p); a.splice(idx,1); setUP(p,a); fillIrPresets(); }

function fillIrPresets(){
  const proto = document.getElementById('ir_proto').value;
  const meta  = IR_PRESETS[proto];
  const sel   = document.getElementById('ir_preset');
  const builtins = (meta && meta.codes) ? meta.codes : [];
  const user = getUP(proto);
  const has = builtins.length || user.length;
  sel.innerHTML='';
  const first=document.createElement('option');
  first.value=''; first.textContent = has ? '\u2014 preset \u2014' : '\u2014 none: capture from the real remote \u2014';
  sel.appendChild(first);
  if(meta && meta.bits) document.getElementById('ir_bits').value = meta.bits;
  builtins.forEach(c=>{
    const o=document.createElement('option');
    o.value=c.v; o.dataset.bits=c.b||meta.bits||''; o.textContent=c.n+'  (0x'+c.v+')';
    sel.appendChild(o);
  });
  if(user.length){
    const grp=document.createElement('optgroup'); grp.label='Saved (captured)';
    user.forEach(c=>{
      const o=document.createElement('option');
      o.value=c.v; o.dataset.bits=c.b||''; o.textContent='\u2605 '+c.n+'  (0x'+c.v+')';
      grp.appendChild(o);
    });
    sel.appendChild(grp);
  }
  sel.disabled = !has;
  renderUserPresets(proto, user);
}
function renderUserPresets(proto, user){
  const box=document.getElementById('ir_user_presets'); if(!box) return;
  if(!user.length){ box.innerHTML=''; return; }
  let h='<div style="color:var(--dim);font-size:11px;margin:6px 0 4px">Saved '+proto+' captures (this browser)</div>';
  user.forEach((c,i)=>{
    h+='<span class="pill" style="margin:0 6px 6px 0">'+c.n+' &middot; 0x'+c.v+' ('+c.b+'b) '
      +'<a href="#" onclick="deleteUP(\''+proto+'\','+i+');return false" style="color:var(--bad);text-decoration:none">&times;</a></span>';
  });
  box.innerHTML=h;
}
function applyIrPreset(){
  const sel=document.getElementById('ir_preset');
  const opt=sel.options[sel.selectedIndex];
  if(!opt || !opt.value) return;
  document.getElementById('ir_hex').value = opt.value;
  if(opt.dataset.bits) document.getElementById('ir_bits').value = opt.dataset.bits;
}

function irRepeatVal(){ return parseInt((document.getElementById('ir_repeat')||{}).value||'0',10)||0; }
function sendIrReplay(){ send('ir:replay:'+irRepeatVal()); }

function sendIrManual(){
  const proto = document.getElementById('ir_proto').value;
  const hex   = document.getElementById('ir_hex').value.trim().replace(/^0x/i,'');
  const bits  = document.getElementById('ir_bits').value;
  if(!/^[0-9A-Fa-f]+$/.test(hex)){ alert('Enter a hex value, e.g. 20DF10EF'); return; }
  send('ir:send:'+proto+':'+hex+':'+bits+':'+irRepeatVal());
}

function applyRfCfg(){
  send('rf:freq:'+document.getElementById('rf_freq').value);
  send('rf:mod:'+document.getElementById('rf_mod').value);
  send('rf:drate:'+document.getElementById('rf_drate').value);
  send('rf:bw:'+document.getElementById('rf_bw').value);
  send('rf:txpower:'+document.getElementById('rf_txpower').value);
  send('rf:repeat:'+document.getElementById('rf_repeat').value);
}
function setBand(mhz){ document.getElementById('rf_freq').value=mhz; send('rf:freq:'+mhz); }
function renderAnalyze(list,peakF,peakR){
  const box=document.getElementById('rf_analyze_spec'); box.innerHTML='';
  if(!list||!list.length) return;
  let lo=127, hi=-127; list.forEach(x=>{ if(x.r<lo)lo=x.r; if(x.r>hi)hi=x.r; });
  const span=Math.max(1,(hi+2)-(lo-2));
  list.forEach(x=>{ const h=Math.round((x.r-(lo-2))/span*100);
    box.insertAdjacentHTML('beforeend','<div class="bar" style="height:'+
      Math.max(2,Math.min(100,h))+'%" title="'+x.f+' MHz : '+x.r+' dBm"></div>'); });
  document.getElementById('rf_analyze_peak').textContent='peak '+peakF+' MHz @ '+peakR+' dBm';
}

function sendRfManual(){
  const proto = document.getElementById('rf_m_proto').value;
  const pulse = document.getElementById('rf_m_pulse').value;
  const bits  = document.getElementById('rf_m_bits').value;
  const hex   = document.getElementById('rf_m_hex').value.trim().replace(/^0x/i,'');
  if(!/^[0-9A-Fa-f]+$/.test(hex)){ alert('Enter a hex value'); return; }
  send('rf:sendmanual:'+proto+':'+pulse+':'+bits+':'+hex);
}

function saveRfCode(){
  const label = document.getElementById('rf_save_label').value.trim() || '';
  send('rf:save:'+label);
}

function renderWifi(list){
  const box=document.getElementById('wifi_list');
  const b=document.getElementById('wifi_btn'); b.disabled=false; b.textContent='Scan WiFi';
  document.getElementById('wifi_status').textContent=(list?list.length:0)+' networks';
  if(!list||!list.length){ box.innerHTML='<div class="m">no networks found</div>'; return; }
  list.sort((a,b)=>b.rssi-a.rssi);
  box.innerHTML = list.map(w=>{
    const bars = w.rssi>-55?'\u2588\u2588\u2588\u2588':w.rssi>-67?'\u2588\u2588\u2588':w.rssi>-78?'\u2588\u2588':'\u2588';
    const lock = w.enc==='open'?'':' \uD83D\uDD12';
    return '<div><span class="u">'+bars+'</span> '+w.rssi+'dBm  ch'+w.ch+'  <b>'+w.ssid+'</b>'+lock+
           '  <span class="m">'+w.enc+' &middot; '+w.bssid+'</span></div>';
  }).join('');
}
function renderBle(list){
  const box=document.getElementById('ble_list');
  const b=document.getElementById('ble_btn'); b.disabled=false; b.textContent='Scan BLE (3s)';
  document.getElementById('ble_status').textContent=(list?list.length:0)+' devices';
  if(!list||!list.length){ box.innerHTML='<div class="m">no BLE devices found (or BLE disabled)</div>'; return; }
  list.sort((a,b)=>b.rssi-a.rssi);
  box.innerHTML = list.map(d=>
    '<div>'+d.rssi+'dBm  <b>'+d.name+'</b>  <span class="m">'+d.addr+'</span></div>').join('');
}
function setRtcNow(){
  const d=new Date();
  send('rtc:set:'+d.getHours()+':'+d.getMinutes()+':'+d.getSeconds());
  const s=document.getElementById('rtc_status'); s.textContent='set'; setTimeout(()=>s.textContent='',2000);
}
// Arrow keys drive Snake while the Apps tab is open.
document.addEventListener('keydown',e=>{
  const apps=document.getElementById('apps');
  if(!apps || !apps.classList.contains('active')) return;
  const k={ArrowUp:'up',ArrowDown:'down',ArrowLeft:'left',ArrowRight:'right'}[e.key];
  if(k){ e.preventDefault(); send('snake:'+k); }
});
// Auto-refresh the RTC once a second while the Apps tab is open.
setInterval(()=>{ const a=document.getElementById('apps'); if(a&&a.classList.contains('active')&&connected) send('rtc:read'); },1000);

function renderRfSaved(list){
  const box = document.getElementById('rf_saved_list'); if(!box) return;
  box.innerHTML = '';
  if(!list || !list.length){ box.innerHTML='<div class="m" style="color:var(--dim)">no saved codes</div>'; return; }
  list.forEach(c=>{
    const row=document.createElement('div');
    row.innerHTML = '<span class="u">'+c.label+'</span> <span class="m">0x'+c.value+' ('+c.bits+'b, proto '+c.proto+')</span> '+
      '<button class="btn" style="padding:3px 10px;font-size:11px" onclick="send(\'rf:sendslot:'+c.i+'\')">Send</button> '+
      '<button class="btn" style="padding:3px 10px;font-size:11px" onclick="send(\'rf:delslot:'+c.i+'\')">Delete</button>';
    box.appendChild(row);
  });
}

connect();
fillIrPresets();
</script>
</body>
</html>
)rawhtml";
