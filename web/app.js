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
var streamURL = document.location.origin+':81/stream?token='+token;
//Without a camera, show a message instead of the video, and disable the sliders that only affect the video.
function noCamera(){
  source.style.display = 'none';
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
//Bluetooth controllers. While pairing, the state is refreshed until a controller connects or the 60 seconds are over.
function showControllers(st){
  var names = st.controllers.join(', ');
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
//Camera Rotation Fix. The Scout saves the rotation with the other settings.
var rotation = 0;
function showRotation() {
  source.style.transform = `rotate(${rotation}deg)`;
}
function rotateImg() {
  rotation += 90;
  if (rotation === 360) {rotation = 0;}
  showRotation();
  control('rotation', rotation);
}
//Sync the sliders with the Scout's current settings, which it saves and restores at boot.
//The JSON keys match the slider ids. Start the video once we know there is a camera.
fetch(document.location.origin+'/status?token='+token).then(checkResponse).then(function(r){return r.json();}).then(function(st){
  for (var k in st) {var el = document.getElementById(k); if (el) {el.value = st[k];}}
  if (st.rotation !== undefined) {rotation = st.rotation; showRotation();}
  if (st.wifi !== undefined) {showWifi(st);}
  if (st.pagepassSet !== undefined) {showPagePassword(st);}
  if (st.controllers !== undefined) {showControllers(st);}
  if (st.camera === 0) {noCamera();} else {source.src = streamURL;}
}).catch(function(e){source.src = streamURL;}); // Status unavailable: try the video anyway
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
  function sendCommand(command){
    control('car', command); // Send the command for controls.
    oldcommand = command;
    commandcounter = 0;
  }
  window.setInterval(function(){
    if (((keyforward) && (keyleft)) || ((keybackward) && (keyleft)) || (keyleft)) {currentcommand = 3;} // Turn Left
    else if (((keyforward) && (keyright)) || ((keybackward) && (keyright)) || (keyright)) {currentcommand = 4;} // Turn Right
    else if (keyforward) {currentcommand = 1;} //Set Direction Forward
    else if (keybackward) {currentcommand = 2;} // Set Direction Backward
    else {currentcommand = 5;} // Stop
    // Send on new input, and every 3 seconds while driving for the failsafe. Not while stopped: a Bluetooth controller may be driving.
    if ((currentcommand != oldcommand) || ((currentcommand != 5) && (commandcounter > 30))){
      sendCommand(currentcommand);}
    else {commandcounter++;} //Increment non-send command counter.
  }, 100);
  //Stop if the page loses focus or is hidden. The keyup may never arrive (e.g. switching window while holding a key),
  //and the 3 second resend above would otherwise keep the Scout driving forever.
  function releaseAll(){
    keyforward = 0; keybackward = 0; keyleft = 0; keyright = 0;
    if (oldcommand != 5) {sendCommand(5);} // Only if this page was driving
  }
  window.addEventListener('blur', releaseAll);
  document.addEventListener('visibilitychange', function(){ if (document.hidden) {releaseAll();} });
