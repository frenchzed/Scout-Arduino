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
 document.addEventListener('keydown',function(keyon){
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
  var oldcommand=0;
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
    if ((currentcommand != oldcommand) || (commandcounter > 30)){ // Limit commands to only send on new input or 3 second interval.
      sendCommand(currentcommand);}
    else {commandcounter++;} //Increment non-send command counter.
  }, 100);
  //Stop if the page loses focus or is hidden. The keyup may never arrive (e.g. switching window while holding a key),
  //and the 3 second resend above would otherwise keep the Scout driving forever.
  function releaseAll(){
    keyforward = 0; keybackward = 0; keyleft = 0; keyright = 0;
    sendCommand(5);
  }
  window.addEventListener('blur', releaseAll);
  document.addEventListener('visibilitychange', function(){ if (document.hidden) {releaseAll();} });
