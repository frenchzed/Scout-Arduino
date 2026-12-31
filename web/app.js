//After a reboot the Scout has a new token and answers 403: reload the page to get it.
//Only once the token has worked, so a page that never had a valid token can't keep reloading.
var tokenWorked = false;
function checkResponse(r){
  if (r.ok) {tokenWorked = true;}
  else if ((r.status == 403) && tokenWorked) {tokenWorked = false; location.reload();}
  return r;
}
function control(variable, value){
  fetch(document.location.origin+'/control?var='+variable+'&val='+value+'&token='+token).then(checkResponse).catch(function(e){});
}
 // Functions to control streaming
var source = document.getElementById('stream');
//On the page's own address: a reverse proxy can send /stream to port 81, else the Scout redirects there.
var streamURL = document.location.origin+'/stream?token='+token;
//Without a camera, show a message instead of the video, disable the sliders that only affect the video, and hide the
//picture settings.
function noCamera(){
  source.style.display = 'none';
  document.getElementById('picturebox').hidden = true;
  document.getElementById('nocam').style.display = 'flex';
  document.getElementById('quality').disabled = true;
  document.getElementById('framesize').disabled = true;
}
//Wi-Fi settings. Saving restarts the Scout, so the page loses it until the phone reconnects.
var wifiInfo = {};
function showWifi(st){
  wifiInfo = st;
  var own = 'its own network ' + st.apName + (st.appassSet ? ' (with a password)' : ' (open)');
  var state = st.wifi === 'home' ? 'Connected to ' + st.ssid + '.' :
              st.wifi === 'fallback' ? "Couldn't join " + st.ssid + ', running ' + own + '.' : 'Running ' + own + '.';
  document.getElementById('wifistate').textContent = state;
}
//Saves settings with POST /settings, after asking. Wi-Fi changes restart the Scout.
function saveSettings(fields, question, done, msgId, restarts, onSaved){
  if (!confirm(question + (restarts ? '\n\nThe Scout will restart.' : ''))) {return;}
  var msg = document.getElementById(msgId);
  var body = Object.keys(fields).map(function(k){return k + '=' + encodeURIComponent(fields[k]);}).join('&');
  msg.textContent = 'Saving...';
  fetch(document.location.origin+'/settings?token='+token, {method: 'POST', body: body,
    headers: {'Content-Type': 'application/x-www-form-urlencoded'}}).then(checkResponse).then(function(r){
    return r.text().then(function(t){ msg.textContent = r.ok ? done : t; if (r.ok && onSaved) {onSaved();} });
  }).catch(function(e){ msg.textContent = "Couldn't reach the Scout."; });
}
function saveWifi(fields, question, done){ saveSettings(fields, question, done, 'wifimsg', true); }
function showPagePassword(st){
  document.getElementById('pagepassstate').textContent = st.pagepassSet ? 'The page asks for a password.' : 'The page doesn\'t ask for a password.';
}
function setPagePassword(){
  var pw = document.getElementById('pagepass').value;
  var msg = document.getElementById('pagepassmsg');
  if (pw.length > 0 && pw.length < 8) {msg.textContent = 'The password needs at least 8 characters.'; return;}
  saveSettings({pagepass: pw}, pw ? 'Ask for this password when loading the page?' : 'Stop asking for a password when loading the page?',
    pw ? 'Saved. The page asks for it from the next time it loads.' : 'Saved. The page no longer asks for a password.', 'pagepassmsg', false,
    function(){ showPagePassword({pagepassSet: pw.length > 0}); });
}
//Status section: the Scout's health and live stats, refreshed every second while the section is open.
//Each tile graphs its value over the last 2 minutes the section was open.
function kb(bytes){ return Math.round(bytes / 1024) + ' KB'; }
function duration(s){
  if (s < 60) {return s + ' s';}
  if (s < 3600) {return Math.floor(s / 60) + ' min';}
  if (s < 86400) {return Math.floor(s / 3600) + ' h ' + Math.floor(s % 3600 / 60) + ' min';}
  return Math.floor(s / 86400) + ' d ' + Math.floor(s % 86400 / 3600) + ' h';
}
//The connected controller with the best measured signal, undefined if none. Its rssi is in dB below the good range, 0: good.
function bestController(st){
  var best;
  (st.controllers || []).forEach(function(c){ if (c.rssi !== undefined && (!best || c.rssi > best.rssi)) {best = c;} });
  return best;
}
function signal(rssi){ return rssi === 0 ? 'good' : rssi + ' dB'; }
//Each tile: its title, the value graphed (undefined: the tile is hidden), the text shown under it, and when to warn.
var tiles = [
  {title: 'Chip temperature', value: function(st){ return st.temp; },
   text: function(st){ return [st.temp.toFixed(1) + ' °C', 'peak ' + st.tempMax.toFixed(1) + ' °C, rough']; },
   warn: function(st){ return st.temp >= 80; }},
  {title: 'CPU load', value: function(st){ return Math.max(st.cpu[0], st.cpu[1]); },
   text: function(st){ return [st.cpu[0] + ' % / ' + st.cpu[1] + ' %', 'core 0 / core 1']; },
   warn: function(st){ return Math.max(st.cpu[0], st.cpu[1]) >= 90; }},
  {title: 'Free memory', value: function(st){ return st.heap / 1024; },
   text: function(st){ return [kb(st.heap), 'lowest ' + kb(st.heapMin) + ', block ' + kb(st.heapBlock)]; },
   warn: function(st){ return st.heapMin < 20480; }},
  {title: 'Wi-Fi signal', value: function(st){ return st.rssi; },
   text: function(st){ return [st.rssi + ' dBm', (st.rssi >= -60 ? 'good' : st.rssi >= -70 ? 'fair' : 'weak') + ', channel ' + st.channel]; },
   warn: function(st){ return st.rssi < -75; }},
  {title: 'Bluetooth signal', value: function(st){ return bestController(st) ? bestController(st).rssi : undefined; },
   text: function(st){ return [signal(bestController(st).rssi), bestController(st).name]; },
   warn: function(st){ return false; }}, //Drove fine at -42 dB, lost just past -44 dB: no useful warning point
  {title: 'Video', value: function(st){ return st.camera ? st.fps : undefined; },
   text: function(st){ return [st.fps.toFixed(1) + ' fps', kb(st.video) + '/s']; },
   warn: function(st){ return false; }}
];
function drawGraph(canvas, values){
  var ratio = window.devicePixelRatio || 1, w = canvas.width = canvas.clientWidth * ratio, h = canvas.height = canvas.clientHeight * ratio;
  var c = canvas.getContext('2d');
  if (values.length < 2) {return;}
  var lo = Math.min.apply(null, values), hi = Math.max.apply(null, values);
  if (hi - lo < 1) {lo -= 0.5; hi += 0.5;}
  c.strokeStyle = '#9a78d2'; c.lineWidth = 2 * ratio; c.beginPath();
  values.forEach(function(v, i){
    var x = w - (values.length - 1 - i) * w / 119, y = h - ratio - (v - lo) / (hi - lo) * (h - 2 * ratio);
    if (i) {c.lineTo(x, y);} else {c.moveTo(x, y);}
  });
  c.stroke();
}
function showHealth(st){
  var box = document.getElementById('tiles');
  tiles.forEach(function(t, i){
    if (!t.el) {
      t.el = document.createElement('div'); t.el.className = 'tile';
      t.el.innerHTML = '<small></small><b></b><small></small><canvas></canvas>';
      t.el.firstChild.textContent = t.title;
      t.values = [];
      box.appendChild(t.el);
    }
    var v = t.value(st);
    t.el.hidden = v === undefined;
    if (v === undefined) {return;}
    var text = t.text(st);
    t.el.children[1].textContent = text[0]; t.el.children[2].textContent = text[1];
    t.el.className = t.warn(st) ? 'tile warn' : 'tile';
    t.values.push(v); if (t.values.length > 120) {t.values.shift();}
    drawGraph(t.el.children[3], t.values);
  });
  var lines = ['Running for ' + duration(st.uptime) + ', started by: ' + st.reset + '.'];
  if (st.psram !== undefined) {lines.push('PSRAM: ' + kb(st.psram) + ' free.');}
  if (st.clients !== undefined) {lines.push("Devices on the Scout's network: " + st.clients + '.');}
  lines.push({stopped: 'Stopped', page: 'Driven from the page', controller: 'Driven by a controller'}[st.driving] +
             ', failsafe stops since boot: ' + st.stops + '.');
  document.getElementById('health').textContent = lines.join('\n');
}
var healthTimer = null;
function refreshHealth(){
  fetch(document.location.origin+'/status?token='+token).then(checkResponse).then(function(r){return r.json();}).then(function(st){
    showHealth(st);
    if (st.controllers !== undefined) {showControllers(st);}
  }).catch(function(e){ document.getElementById('health').textContent = "Couldn't reach the Scout."; });
}
document.getElementById('healthbox').addEventListener('toggle', function(){
  window.clearInterval(healthTimer); healthTimer = null;
  if (this.open) {refreshHealth(); healthTimer = window.setInterval(function(){
    if (!document.getElementById('settings').hidden) {refreshHealth();}
  }, 1000);}
});
//Bluetooth controllers. While pairing, the state is refreshed until a controller connects or the 60 seconds are over.
function showControllers(st){
  var names = st.controllers.map(function(c){ return c.rssi === undefined ? c.name : c.name + ' (signal ' + signal(c.rssi) + ')'; }).join(', ');
  var state = names ? 'Connected: ' + names + '.' : 'No controller connected.';
  if (st.pairing) {state += ' Pairing, ' + st.pairing + ' seconds left: put the controller in pairing mode.';}
  document.getElementById('controllerstate').textContent = state;
  document.getElementById('controllerbox').hidden = false;
}
var pairingTimer = null;
function refreshControllers(){
  fetch(document.location.origin+'/status?token='+token).then(checkResponse).then(function(r){return r.json();}).then(function(st){
    showControllers(st);
    if (!st.pairing) {window.clearInterval(pairingTimer); pairingTimer = null;}
  }).catch(function(e){});
}
function controllerRequest(value, done){
  var msg = document.getElementById('controllermsg');
  fetch(document.location.origin+'/control?var=controller&val='+value+'&token='+token).then(checkResponse).then(function(r){
    msg.textContent = r.ok ? done : "Bluetooth isn't running on the Scout.";
    if (!r.ok) {return;}
    window.setTimeout(refreshControllers, 500);
    if (value && !pairingTimer) {pairingTimer = window.setInterval(refreshControllers, 2000);}
  }).catch(function(e){ msg.textContent = "Couldn't reach the Scout."; });
}
function pairController(){ controllerRequest(1, 'Pairing.'); }
function forgetControllers(){
  if (!confirm('Forget all the paired controllers? They need pairing again to drive the Scout.')) {return;}
  controllerRequest(0, 'Forgotten.');
}
function joinNetwork(){
  var ssid = document.getElementById('ssid').value;
  if (!ssid) {document.getElementById('wifimsg').textContent = 'Enter the network name.'; return;}
  saveWifi({ssid: ssid, pass: document.getElementById('pass').value}, 'Join ' + ssid + ' at startup?',
    'Saved. The Scout is restarting and joining ' + ssid + '. Connect this phone to ' + ssid +
    ' and open the address shown on the serial port, or in your router\'s list of devices as ' + wifiInfo.hostname + '. ' +
    "If it can't join, it starts its own network " + wifiInfo.apName + ' again within about 20 seconds.');
}
function forgetNetwork(){
  saveWifi({ssid: ''}, 'Forget the network and always start the Scout\'s own network?',
    'Saved. The Scout is restarting with its own network ' + wifiInfo.apName + '.');
}
function setApPassword(){
  var appass = document.getElementById('appass').value;
  if (appass.length > 0 && appass.length < 8) {document.getElementById('wifimsg').textContent = 'The password needs at least 8 characters.'; return;}
  saveWifi({appass: appass}, appass ? 'Set this password for the Scout\'s own network?' : 'Remove the password of the Scout\'s own network?',
    'Saved. The Scout is restarting. Its own network ' + wifiInfo.apName + (appass ? ' now needs this password.' : ' is now open.'));
}
//Firmware update. Once the Scout is back, the driving commands get a 403 and the page reloads,
//which loads the status and so confirms the new firmware.
function updateFirmware(){
  var file = document.getElementById('fwfile').files[0];
  var msg = document.getElementById('fwmsg');
  if (!file) {msg.textContent = 'Choose the firmware file.'; return;}
  if (!confirm('Update the firmware with ' + file.name + '?\n\nThe Scout will stop and restart.')) {return;}
  var x = new XMLHttpRequest();
  x.open('POST', document.location.origin+'/update?token='+token);
  x.setRequestHeader('X-OTA-Password', document.getElementById('fwpass').value);
  x.upload.onprogress = function(e){ if (e.lengthComputable) {msg.textContent = 'Uploading, ' + Math.round(100 * e.loaded / e.total) + '%';} };
  x.onload = function(){
    if (x.status == 403) {checkResponse({ok: false, status: 403}); return;}
    msg.textContent = (x.status == 200) ? 'Updated. The Scout is restarting, this page reloads when it\'s back.' : x.responseText;
  };
  x.onerror = function(){ msg.textContent = "Couldn't reach the Scout."; };
  msg.textContent = 'Uploading...';
  x.send(file);
}
//The page always fills the window. Where the browser can make it full screen too, hiding its own bars, a button does it.
//iPhones can't, except for <video>: there, saving the page to the home screen opens it without them.
if (document.fullscreenEnabled) {document.getElementById('fullscreen').hidden = false;}
function toggleFullscreen(){
  if (document.fullscreenElement) {document.exitFullscreen().catch(function(e){});}
  else {document.documentElement.requestFullscreen().catch(function(e){});}
}
//Settings: a panel over the driving view
function openSettings(){ document.getElementById('settings').hidden = false; }
function closeSettings(){ document.getElementById('settings').hidden = true; }
//Video only: the pads hide and the video fills the screen. Its button turns it on and off, and it turns on by
//itself when a controller connects, off when the last one disconnects.
var videoOnly = false;
function setVideoOnly(on){
  videoOnly = on;
  document.getElementById('drive').classList.toggle('videoonly', on);
  document.getElementById('videoonly').setAttribute('aria-pressed', on ? 'true' : 'false');
}
var controllersConnected = 0;
function followControllers(st){
  var n = st.controllers.length;
  if (n && !controllersConnected) {setVideoOnly(true);}
  else if (!n && controllersConnected) {setVideoOnly(false);}
  controllersConnected = n;
}
//With controllers in the firmware, the page checks every 3 seconds whether one is connected, while it shows the
//driving view. The settings ask for the state themselves.
function watchControllers(){
  window.setInterval(function(){
    if (document.hidden || !document.getElementById('settings').hidden) {return;}
    fetch(document.location.origin+'/status?token='+token).then(checkResponse).then(function(r){return r.json();}).then(function(st){
      if (st.controllers === undefined) {return;}
      showControllers(st);
      followControllers(st);
    }).catch(function(e){});
  }, 3000);
}
//Camera rotation, in quarter turns. The Scout saves it with the other settings, and its camera does the 180 degree
//part: the page only turns the video by the remaining 90, when there is one. The 'turned' class does it, and gives
//the frame the upright video's shape, see style.css.
var rotation = 0;
function showRotation() {
  document.getElementById('drive').classList.toggle('turned', rotation % 180 !== 0);
}
function rotateImg() {
  rotation += 90;
  if (rotation === 360) {rotation = 0;}
  showRotation();
  control('rotation', rotation);
}
//Sync the sliders and the checkbox with the Scout's current settings, which it saves and restores at boot.
//The JSON keys match their ids. Start the video once we know there is a camera.
fetch(document.location.origin+'/status?token='+token).then(checkResponse).then(function(r){return r.json();}).then(function(st){
  for (var k in st) {
    var el = document.getElementById(k);
    if (el && el.type === 'checkbox') {el.checked = !!st[k];} else if (el) {el.value = st[k];}
  }
  if (st.rotation !== undefined) {rotation = st.rotation; showRotation();}
  if (st.wifi !== undefined) {showWifi(st);}
  if (st.pagepassSet !== undefined) {showPagePassword(st);}
  if (st.controllers !== undefined) {showControllers(st); followControllers(st); watchControllers();}
  if (st.uptime !== undefined) {showHealth(st);}
  if (st.camera === 0) {noCamera();} else {startVideo();}
}).catch(function(e){startVideo();}); // Status unavailable: try the video anyway
//The video stops while the page is hidden (another tab, phone screen off), so the Scout's camera can sleep and it
//stops sending frames nobody sees. It starts again when the page shows.
var videoOn = false;
function startVideo(){ videoOn = true; if (!document.hidden) {source.src = streamURL;} }
//When the connection to the Scout breaks (the Wi-Fi dropped, or it moved to another access point), the video's
//breaks too, and the image just stops changing. openSocket() calls this once it reconnects. A new address each time,
//so the browser fetches it again.
var videoRestarts = 0;
function restartVideo(){ if (videoOn && !document.hidden) {source.src = streamURL + '&n=' + (++videoRestarts);} }
document.addEventListener('visibilitychange', function(){
  if (!videoOn) {return;}
  if (document.hidden) {source.removeAttribute('src');} else {source.src = streamURL;}
});
// Functions for Controls via Keypress
var keyforward=0;
var keybackward=0;
var keyleft=0 ;
var keyright=0;
// Emulate Keypress with Touch
var fwdpress = new KeyboardEvent('keydown', {'keyCode':38, 'which':38});
var fwdrelease = new KeyboardEvent('keyup', {'keyCode':38, 'which':38});
var backpress = new KeyboardEvent('keydown', {'keyCode':40, 'which':40});
var backrelease = new KeyboardEvent('keyup', {'keyCode':40, 'which':40});
var leftpress = new KeyboardEvent('keydown', {'keyCode':37, 'which':37});
var leftrelease = new KeyboardEvent('keyup', {'keyCode':37, 'which':37});
var rightpress = new KeyboardEvent('keydown', {'keyCode':39, 'which':39});
var rightrelease = new KeyboardEvent('keyup', {'keyCode':39, 'which':39});
//On-screen buttons: holding one acts like holding its arrow key. Pointer events cover touch, pen and mouse. Lifting the
//finger, sliding off, or the browser taking the touch over (pointercancel) releases it. A long press opens no menu.
[['forward', fwdpress, fwdrelease], ['backward', backpress, backrelease],
 ['turnleft', leftpress, leftrelease], ['turnright', rightpress, rightrelease]].forEach(function(b){
  var el = document.getElementById(b[0]);
  el.addEventListener('pointerdown', function(e){ e.preventDefault(); el.classList.add('held'); document.dispatchEvent(b[1]); });
  ['pointerup', 'pointerleave', 'pointercancel'].forEach(function(type){
    el.addEventListener(type, function(){ el.classList.remove('held'); document.dispatchEvent(b[2]); });
  });
  el.addEventListener('contextmenu', function(e){ e.preventDefault(); });
});
//Keypress Events
 //Not while typing in a text field, where the arrow keys move the cursor
 function typing(e){ return (e.target.tagName === 'INPUT') && (e.target.type === 'text' || e.target.type === 'password'); }
 document.addEventListener('keydown',function(keyon){
  if (typing(keyon)) {return;}
  if ((keyon.keyCode >= 37) && (keyon.keyCode <= 40)) {keyon.preventDefault();} // Arrows drive the Scout, leave other keys (Tab, F5...) alone
    if ((keyon.keyCode == '38') && (!keybackward) && (!keyforward)) {keyforward = 1;}
    else if ((keyon.keyCode == '40') && (!keyforward) && (!keybackward)){keybackward = 1;}
    else if ((keyon.keyCode == '37') && (!keyright) && (!keyleft)){keyleft = 1;}
    else if ((keyon.keyCode == '39') && (!keyleft) && (!keyright)){keyright = 1;}
  });
  //KeyRelease Events
  document.addEventListener('keyup',function(keyoff){
    if ((keyoff.keyCode == '38') || (keyoff.keyCode == '40')) {keyforward = 0;keybackward = 0;}
    else if ((keyoff.keyCode == '37') || (keyoff.keyCode == '39')) {keyleft = 0;keyright = 0;}
  });
  //Send Commands to Scout
  var currentcommand=0;
  var oldcommand=5; // Stopped: opening the page doesn't send a stop, which would interrupt a Bluetooth controller
  var commandcounter=0;
  //Drive commands go over a WebSocket, so they arrive in order, and the Scout stops straight away if this page
  //closes while driving. Its first message is the token: the Scout closes it if that's wrong. Until it's open, or
  //if it closes, they go to /control like the settings, which answers 403 after a restart so the page reloads.
  //It reconnects every 2 seconds. When one that opened closes, /status checks the token: after a restart the Scout
  //refuses the old one, and the page reloads instead of retrying forever.
  //Once one reopens after a close, the video restarts, as it broke too.
  var socket = null, socketOpened = false;
  function openSocket(){
    var s;
    try {s = new WebSocket(document.location.origin.replace(/^http/, 'ws') + '/ws');}
    catch (e) {return;} // Not served by the Scout (the page opened as a file)
    s.onopen = function(){
      s.send('token ' + token); socket = s;
      if (socketOpened) {restartVideo();}
      socketOpened = true;
    };
    s.onclose = function(){
      if (socket === s) {socket = null; fetch(document.location.origin+'/status?token='+token).then(checkResponse).catch(function(e){});}
      window.setTimeout(openSocket, 2000);
    };
  }
  openSocket();
  //A message every 2 seconds, which the Scout ignores. When the Wi-Fi drops, the connection breaks without closing,
  //and nothing shows it until something is sent: this closes it within seconds, rather than at the next command.
  window.setInterval(function(){ if (socket && (socket.readyState === WebSocket.OPEN)) {socket.send('ping');} }, 2000);
  //Leaving the page can keep it in the browser's back/forward cache, socket open: close it, it reconnects if the page is back
  window.addEventListener('pagehide', function(){ if (socket) {socket.close();} });
  function sendCommand(command){
    if (socket && (socket.readyState === WebSocket.OPEN)) {socket.send('car ' + command);}
    else {control('car', command);}
    oldcommand = command;
    commandcounter = 0;
  }
  window.setInterval(function(){
    if (((keyforward) && (keyleft)) || ((keybackward) && (keyleft)) || (keyleft)) {currentcommand = 3;} // Turn Left
    else if (((keyforward) && (keyright)) || ((keybackward) && (keyright)) || (keyright)) {currentcommand = 4;} // Turn Right
    else if (keyforward) {currentcommand = 1;} //Set Direction Forward
    else if (keybackward) {currentcommand = 2;} // Set Direction Backward
    else {currentcommand = 5;} // Stop
    // Send on new input, and every second while driving for the 4 second failsafe, so a late request or two doesn't stop
    // the Scout. Not while stopped: a Bluetooth controller may be driving.
    if ((currentcommand != oldcommand) || ((currentcommand != 5) && (commandcounter > 8))){
      sendCommand(currentcommand);}
    else {commandcounter++;} //Increment non-send command counter.
  }, 100);
  //Stop if the page loses focus or is hidden. The keyup may never arrive (e.g. switching window while holding a key),
  //and the resend every second above would otherwise keep the Scout driving forever.
  function releaseAll(){
    keyforward = 0; keybackward = 0; keyleft = 0; keyright = 0;
    if (oldcommand != 5) {sendCommand(5);} // Only if this page was driving
  }
  window.addEventListener('blur', releaseAll);
  document.addEventListener('visibilitychange', function(){ if (document.hidden) {releaseAll();} });
