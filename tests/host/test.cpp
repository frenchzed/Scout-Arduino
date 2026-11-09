// Host tests for app_server.cpp: the web server's handlers, settings, Wi-Fi, firmware updates, page password,
// controllers and status, built with g++ against the stubs in stubs/. Run them with tests/host/run.sh.
// Each CHECK() that fails prints its line, and the last line counts them. The [serial] lines are the Scout's log.
#include <vector>
#include "Arduino.h"
#include "esp_http_server.h"
#include "esp_camera.h"
#include "Preferences.h"
#include "WiFi.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "Update.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
std::map<std::string,int32_t> nvs; std::map<std::string,std::string> nvsStr; int nvsWrites=0; bool nvsOpenFails=false, nvsWriteFails=false; int nvsGetStrMissing=0;
WiFiT WiFi{WIFI_MODE_AP}; const char* apName="Scout32"; const char* apPassword=""; const char* hostname="Scout32"; const char* pagePassword=""; String wifiHome; bool wifiFallback=false;
UpdateT Update; esp_ota_img_states_t otaState=ESP_OTA_IMG_UNDEFINED; esp_partition_t part1{"app1"}; int markedValid=0, markedInvalid=0, timerStops=0;
const esp_partition_t* esp_ota_get_running_partition(){return &part1;}
int esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t*s){*s=otaState; return 0;}
int esp_ota_mark_app_valid_cancel_rollback(){markedValid++; return 0;} int esp_ota_mark_app_invalid_rollback_and_reboot(){markedInvalid++; return 0;}
esp_app_desc_t appDesc{{0xfe,0xdc,0xba,0x98,0x76,0x54,0x32,0x10,0xff}}; const esp_app_desc_t* esp_app_get_description(){return &appDesc;}
int esp_timer_stop(esp_timer_handle_t){timerStops++; return 0;}
void (*lastTimerCb)(void*)=nullptr; unsigned long long lastTimerUs=0;
int restarts=0, timerStarts=0; void esp_restart(){restarts++;}
int esp_timer_create(const esp_timer_create_args_t*a, esp_timer_handle_t*t){ if(!a->callback) abort(); lastTimerCb=a->callback; *t=(void*)1; return 0;}
int esp_timer_start_once(esp_timer_handle_t, unsigned long long us){ lastTimerUs=us; timerStarts++; return 0;}
SerialT Serial; unsigned long now=0; unsigned long millis(){return now;}
std::map<int,uint32_t> pins; void ledcWrite(int p,uint32_t d){pins[p]=d;} void digitalWrite(int p,int v){pins[1000+p]=v;}
const int MotorLeftForward=12, MotorRightForward=15, MotorLeftReverse=13, MotorRightReverse=14, LEDPIN=4;
static int sfs(sensor_t*s,framesize_t f){s->status.framesize=f;return 0;}
static int sq(sensor_t*s,int q){s->status.quality=q;return 0;}
static int sb(sensor_t*s,int v){s->status.brightness=v;return 0;} static int sc(sensor_t*s,int v){s->status.contrast=v;return 0;}
static int ss(sensor_t*s,int v){s->status.saturation=v;return 0;} static int sh(sensor_t*s,int v){s->status.hmirror=v;return 0;} static int sv(sensor_t*s,int v){s->status.vflip=v;return 0;}
sensor_t cam; bool haveCam=true;
sensor_t *esp_camera_sensor_get(){return haveCam?&cam:NULL;}
// Frames the camera gives, by start time in µs (none by default), and when it last woke up
std::vector<int64_t> frameStarts; size_t framesTaken=0; int64_t wokeAt=0; camera_fb_t stubFb; uint8_t stubJpeg[4];
camera_fb_t *esp_camera_fb_get(){ if(framesTaken>=frameStarts.size()) return NULL; int64_t t=frameStarts[framesTaken++];
  stubFb={stubJpeg,sizeof(stubJpeg),PIXFORMAT_JPEG,{(time_t)(t/1000000),(suseconds_t)(t%1000000)}}; return &stubFb; }
void esp_camera_fb_return(camera_fb_t*){}
int camWakes=0, camDones=0; int64_t cameraWake(){camWakes++; return wokeAt;} void cameraDone(){camDones++;}
#include "idf_query.inc"
size_t httpd_req_get_url_query_len(httpd_req_t*r){return r->query.size();}
esp_err_t httpd_req_get_url_query_str(httpd_req_t*r,char*b,size_t n){ if(r->query.empty()) return ESP_ERR_NOT_FOUND; snprintf(b,n,"%s",r->query.c_str()); return r->query.size()>=n?ESP_ERR_HTTPD_RESULT_TRUNC:ESP_OK;}
esp_err_t httpd_resp_send_err(httpd_req_t*r,httpd_err_code_t c,const char*m){r->code=c==HTTPD_403_FORBIDDEN?403:c==HTTPD_401_UNAUTHORIZED?401:400;r->body=m;return ESP_OK;}
esp_err_t httpd_resp_send_500(httpd_req_t*r){r->code=500;return ESP_OK;}
esp_err_t httpd_resp_send_404(httpd_req_t*r){r->code=404;return ESP_OK;}
esp_err_t httpd_ws_recv_frame(httpd_req_t*r,httpd_ws_frame_t*f,size_t max){ f->type=(httpd_ws_type_t)r->wstype; f->len=r->wsdata.size();
  if(!max) return ESP_OK; if(f->len>max) return ESP_FAIL; memcpy(f->payload,r->wsdata.data(),f->len); return ESP_OK; }
esp_err_t httpd_resp_send(httpd_req_t*r,const char*b,ssize_t n){if(!r->code)r->code=r->status.empty()?200:atoi(r->status.c_str()); if(b)r->body.assign(b,n<0?strlen(b):n);return ESP_OK;}
esp_err_t httpd_resp_send_chunk(httpd_req_t*r,const char*b,ssize_t n){r->code=200;if(b)r->body.append(b,n);return ESP_OK;}
std::map<std::string,std::string> respHdrs; esp_err_t httpd_resp_set_hdr(httpd_req_t*,const char*f,const char*v){respHdrs[f]=v; return ESP_OK;}
esp_err_t httpd_resp_set_type(httpd_req_t*r,const char*t){r->type=t;return ESP_OK;}
esp_err_t httpd_resp_set_status(httpd_req_t*r,const char*s){r->status=s;return ESP_OK;}
int httpd_req_recv(httpd_req_t*r,char*b,size_t n){ if(r->timeouts){r->timeouts--; return HTTPD_SOCK_ERR_TIMEOUT;} size_t k=std::min(n,(size_t)3); k=std::min(k,r->reqbody.size()-r->recvpos); if(!k) return 0; memcpy(b,r->reqbody.data()+r->recvpos,k); r->recvpos+=k; return k;}
std::string hdrPw; bool hasHdr=false;
std::string authHdr; bool hasAuth=false;
std::string hostHdr;
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*,const char*f,char*b,size_t n){ if(!strcmp(f,"Host")){ if(hostHdr.empty()) return ESP_ERR_NOT_FOUND; snprintf(b,n,"%s",hostHdr.c_str()); return hostHdr.size()>=n?ESP_ERR_HTTPD_RESULT_TRUNC:ESP_OK;} if(!strcmp(f,"Authorization")){ if(!hasAuth) return ESP_ERR_NOT_FOUND; snprintf(b,n,"%s",authHdr.c_str()); return authHdr.size()>=n?ESP_ERR_HTTPD_RESULT_TRUNC:ESP_OK;} if(strcmp(f,"X-OTA-Password")||!hasHdr) return ESP_ERR_NOT_FOUND; snprintf(b,n,"%s",hdrPw.c_str()); return hdrPw.size()>=n?ESP_ERR_HTTPD_RESULT_TRUNC:ESP_OK;}
bool btUp=true; int pairCalls=0, forgetCalls=0; std::vector<std::string> ctlNames={"",""}; int pairLeft=0;
bool pairController(){ if(!btUp) return false; pairCalls++; return true; }
bool forgetControllers(){ if(!btUp) return false; forgetCalls++; return true; }
std::vector<int> ctlSignals={127,127};
bool controllerName(int i,char*o,size_t n,int*sig){ if(i<0||i>=(int)ctlNames.size()) return false; snprintf(o,n,"%s",ctlNames[i].c_str()); *sig=ctlSignals[i]; return true; }
int pairingLeft(){ return pairLeft; }
bool ctlBuilt=true; const bool* ctlBuiltPtr=&ctlBuilt;
#define ControllersBuiltIn (*ctlBuiltPtr)
int64_t usNow=0; int64_t esp_timer_get_time(){return usNow;} float chipTemp=NAN; float temperatureRead(){return chipTemp;}
uint32_t idleUs[2]={0,0}; uint32_t ulTaskGetIdleRunTimeCounterForCore(int c){return idleUs[c];}
EspT ESP; bool havePsram=false; esp_reset_reason_t resetWhy=ESP_RST_POWERON; esp_reset_reason_t esp_reset_reason(){return resetWhy;}
#include "app_server_part.cpp" // app_server.cpp without startCameraServer(), made by run.sh

int fails=0, checks=0;
#define CHECK(c) do{checks++; if(!(c)){fails++; printf("FAIL line %d: %s\n",__LINE__,#c);}}while(0)
httpd_req_t ctl(const char*var,const char*val,const char*tok=nullptr){ httpd_req_t r{}; r.query=std::string("var=")+var+"&val="+val+"&token="+(tok?tok:token); cmd_handler(&r); return r; }
std::string status(){ httpd_req_t r{}; r.query=std::string("token=")+token; status_handler(&r); return r.body; }
// Simulated boot: globals back to their initial values, camera as setup() leaves it, then loadSettings()
void boot(){ speed=8*endpoint; trim=0; lights=0; rotation=0; mirror=0; carcommand=5; actstate=stp; settings=Preferences(); settingsOpen=false;
  cam={PIXFORMAT_JPEG,{FRAMESIZE_QVGA,10,0,1,1,1,1},sfs,sq,sb,sc,ss,sh,sv}; pins.clear(); loadSettings(); }
httpd_req_t post(std::string body, int timeouts=0, const char*tok=nullptr){ httpd_req_t r{}; r.query=std::string("token=")+(tok?tok:token); r.reqbody=body; r.content_len=body.size(); r.timeouts=timeouts; settings_handler(&r); return r; }
#include <string>
static bool jsonValid(const std::string&j){ std::string cmd="python3 -c 'import json,sys; json.loads(sys.stdin.read())' <<'XEOF'\n"+j+"\nXEOF"; return system(cmd.c_str())==0; }
void wifiTests(); void otaTests(); void authTests(); void controllerTests(); void healthTests(); void socketTests();
// The status without the health fields, which healthTests() checks
std::string noHealth(std::string st){ size_t a=st.find("\"uptime\""), b=st.find("\"stops\""); if(a==std::string::npos||b==std::string::npos) return st; b=st.find(',',b); return st.erase(a,b+1-a); }
int main(){
  strcpy(token,"0123456789abcdef0123456789abcdef");
  printf("-- fresh flash\n"); boot();
  CHECK(nvs.empty()); CHECK(speed==8*endpoint && trim==0 && lights==0 && rotation==0);
  CHECK(pins.count(4)==0); // nothing applied
  printf("%s\n",status().c_str());
  CHECK(noHealth(status())=="{\"camera\":1,\"framesize\":5,\"quality\":10,\"brightness\":0,\"contrast\":1,\"saturation\":1,\"mirror\":0,\"speed\":8,\"trim\":0,\"rotation\":0,\"wifi\":\"ap\",\"ssid\":\"\",\"apName\":\"Scout32\",\"hostname\":\"Scout32\",\"appassSet\":0,\"pagepassSet\":0,\"firmware\":\"fedcba9876543210\",\"controllers\":[],\"pairing\":0,\"flash\":0}");
  printf("-- video on port 80: redirected to port 81 of the same host\n");
  auto redirect=[](const char*host){ hostHdr=host; respHdrs.clear(); httpd_req_t r{}; r.query="token=abc"; stream_redirect_handler(&r); hostHdr=""; return r.code==307?respHdrs["Location"]:std::to_string(r.code); };
  CHECK(redirect("192.168.4.1")=="http://192.168.4.1:81/stream?token=abc");
  CHECK(redirect("10.6.101.204:80")=="http://10.6.101.204:81/stream?token=abc");
  CHECK(redirect("")=="404"); // No Host header
  printf("-- changes\n");
  CHECK(ctl("speed","3").code==200); CHECK(nvs["speed"]==3 && nvsWrites==1 && speed==3*endpoint);
  CHECK(ctl("speed","3").code==200); CHECK(nvsWrites==1); // unchanged: no write
  ctl("trim","5000"); CHECK(nvs["trim"]==1024 && trim==8192);
  ctl("trim","-5000"); CHECK(nvs["trim"]==-1024 && trim==-8192);
  ctl("flash","-5"); CHECK(nvs["flash"]==0 && lights==0 && pins[4]==0);
  ctl("flash","200"); CHECK(nvs["flash"]==200 && pins[4]==200);
  ctl("quality","5"); CHECK(nvs["quality"]==10 && cam.status.quality==10);
  ctl("quality","40"); CHECK(nvs["quality"]==40 && cam.status.quality==40);
  ctl("framesize","99"); CHECK(nvs["framesize"]==6 && cam.status.framesize==FRAMESIZE_CIF);
  ctl("framesize","2"); CHECK(nvs["framesize"]==2 && cam.status.framesize==FRAMESIZE_QCIF);
  ctl("brightness","5"); CHECK(nvs["brightness"]==2 && cam.status.brightness==2);
  ctl("contrast","-9"); CHECK(nvs["contrast"]==-2 && cam.status.contrast==-2);
  ctl("saturation","0"); CHECK(nvs["saturation"]==0 && cam.status.saturation==0);
  ctl("mirror","7"); CHECK(nvs["mirror"]==1 && cam.status.hmirror==0); // Mirroring turns the sensor's mirror off
  CHECK(camWakes==camDones && camWakes>0); // The camera woken for each camera setting, and let go
  { int w=camWakes; ctl("speed","4"); CHECK(camWakes==w); ctl("speed","3"); } // Not for the others
  { httpd_req_t r{}; r.query=std::string("token=")+token; capture_handler(&r); CHECK(r.code==500 && camWakes==camDones); } // No frame: let go too
  { auto capture=[](int64_t woke, std::vector<int64_t> starts){ wokeAt=woke; frameStarts=starts; framesTaken=0;
      httpd_req_t r{}; r.query=std::string("token=")+token; capture_handler(&r); int64_t t=stubFb.timestamp.tv_sec*1000000LL+stubFb.timestamp.tv_usec;
      wokeAt=0; frameStarts.clear(); return r.code==200 ? t : -1; };
    // Just woken: skips the frame from before the sleep, and those started in the first 500 ms
    CHECK(capture(10000000,{9900000,10010000,10200000,10490000,10510000})==10510000 && framesTaken==5);
    CHECK(capture(0,{20000000})==20000000); // Awake for long: the first frame
    CHECK(capture(10000000,{9900000,10010000})==-1 && camWakes==camDones); } // No good frame: an error
  { wokeAt=0; frameStarts={1000000,2000000}; framesTaken=0; memcpy(stubJpeg,"JPEG",4); httpd_req_t r{}; r.query=std::string("token=")+token;
    stream_handler(&r); frameStarts.clear(); std::string b="\r\n--" PART_BOUNDARY "\r\n", part="Content-Type: image/jpeg\r\nContent-Length: 4\r\n\r\nJPEG"+b;
    CHECK(r.body==b+part+part && camWakes==camDones); } // A boundary right after each frame, and one before the first (VLC needs it)
  const char* rots[][2]={{"90","90"},{"450","90"},{"-90","270"},{"100","90"},{"360","0"},{"abc","0"},{"180","180"},{"2147483647","90"},{"-2147483648","180"}};
  for(auto&r:rots){ ctl("rotation",r[0]); CHECK(nvs["rotation"]==atoi(r[1]) && rotation==atoi(r[1])); if(rotation!=atoi(r[1])) printf("  rot %s -> %d\n",r[0],rotation);}
  ctl("rotation","180");
  // The camera does the 180 degree part: flip and mirror off, as setup() turns them on (as upstream) for 0
  CHECK(cam.status.vflip==0 && cam.status.hmirror==1); // Mirrored: the mirror stays on
  ctl("mirror","0"); CHECK(cam.status.vflip==0 && cam.status.hmirror==0);
  ctl("rotation","90"); CHECK(cam.status.vflip==1 && cam.status.hmirror==1);
  ctl("mirror","1"); CHECK(cam.status.vflip==1 && cam.status.hmirror==0);
  ctl("rotation","180");
  int w=nvsWrites; size_t n=nvs.size();
  CHECK(ctl("car","1").code==200); CHECK(nvsWrites==w && nvs.size()==n && carcommand==1);
  CHECK(pins[12]==(uint32_t)(3*endpoint+(-8192))); // speed 3 with trim -1024 on the left
  ctl("speed","4"); CHECK(pins[12]==(uint32_t)(4*endpoint-8192)); // applied while moving, still works
  ctl("car","5");
  CHECK(ctl("bogus","1").code==500); CHECK(nvs.count("bogus")==0);
  CHECK(ctl("speed","1","ffffffffffffffffffffffffffffffff").code==403); CHECK(nvs["speed"]==4);
  printf("%s\n",status().c_str());
  printf("-- reboot\n"); w=nvsWrites; boot();
  CHECK(nvsWrites==w); // loading doesn't write
  CHECK(speed==4*endpoint && trim==-8192 && lights==200 && rotation==180 && pins[4]==200);
  CHECK(cam.status.quality==40 && cam.status.framesize==FRAMESIZE_QCIF);
  CHECK(cam.status.brightness==2 && cam.status.contrast==-2 && cam.status.saturation==0);
  CHECK(cam.status.vflip==0 && cam.status.hmirror==1); // Rotation 180 and mirrored
  CHECK(pins.count(12)==0); // motors not started by speed/trim
  printf("%s\n",status().c_str());
  CHECK(noHealth(status())=="{\"camera\":1,\"framesize\":2,\"quality\":40,\"brightness\":2,\"contrast\":-2,\"saturation\":0,\"mirror\":1,\"speed\":4,\"trim\":-1024,\"rotation\":180,\"wifi\":\"ap\",\"ssid\":\"\",\"apName\":\"Scout32\",\"hostname\":\"Scout32\",\"appassSet\":0,\"pagepassSet\":0,\"firmware\":\"fedcba9876543210\",\"controllers\":[],\"pairing\":0,\"flash\":200}");
  printf("-- out of range values in flash are clamped\n");
  nvs["speed"]=99; nvs["flash"]=-3; nvs["framesize"]=-1; nvs["rotation"]=45; boot();
  CHECK(speed==8*endpoint && lights==0 && cam.status.framesize==FRAMESIZE_96X96 && rotation==0);
  printf("-- no camera\n"); haveCam=false; w=nvsWrites; boot();
  CHECK(ctl("quality","20").code==500 && ctl("framesize","1").code==500); CHECK(nvsWrites==w && nvs["quality"]==40);
  CHECK(ctl("brightness","0").code==500 && ctl("mirror","0").code==500); CHECK(nvsWrites==w && nvs["mirror"]==1);
  CHECK(ctl("speed","5").code==200 && nvs["speed"]==5);
  printf("%s\n",status().c_str());
  haveCam=true;
  printf("-- NVS can't be opened\n"); nvsOpenFails=true; w=nvsWrites; boot();
  CHECK(speed==8*endpoint && lights==0);
  CHECK(ctl("speed","2").code==200 && speed==2*endpoint && nvsWrites==w);
  nvsOpenFails=false; boot();
  wifiTests();
  otaTests();
  authTests();
  controllerTests();
  healthTests();
  socketTests();
  printf("%d/%d checks passed\n",checks-fails,checks); return fails!=0;
}

void wifiTests(){
  printf("-- wifi: defaults\n");
  nvsStr.clear(); restarts=timerStarts=0;
  CHECK(savedStringSetting("wifi_ssid","dflt")=="dflt"); CHECK(nvsGetStrMissing==0); // no error logged for missing keys
  wifiHome=""; wifiFallback=false; WiFi.m=WIFI_MODE_AP;
  std::string st=status(); printf("%s\n",st.c_str());
  CHECK(st.find("\"wifi\":\"ap\",\"ssid\":\"\",\"apName\":\"Scout32\",\"hostname\":\"Scout32\",\"appassSet\":0,")!=std::string::npos);
  printf("-- join\n");
  auto r=post("ssid=My+Home%20Net&pass=p%40ss+w%2Bd%26%3D");
  CHECK(r.code==200 && r.body=="Saved, restarting"); CHECK(nvsStr["wifi_ssid"]=="My Home Net" && nvsStr["wifi_pass"]=="p@ss w+d&="); CHECK(nvsStr.count("ap_pass")==0);
  CHECK(timerStarts==1 && restarts==0 && carcommand==5);
  CHECK(savedStringSetting("wifi_ssid","dflt")=="My Home Net");
  printf("-- join split over many recv() calls with timeouts\n");
  r=post("ssid=abc&pass=12345678",3); CHECK(r.code==200 && nvsStr["wifi_ssid"]=="abc" && nvsStr["wifi_pass"]=="12345678");
  printf("-- stalled upload: gives up after 3 timeouts, saves nothing\n");
  { int t0=timerStarts; r=post("ssid=stall&pass=12345678",4); CHECK(r.code==0 && nvsStr["wifi_ssid"]=="abc" && timerStarts==t0); }
  printf("-- ssid without pass = open network\n");
  r=post("ssid=Open"); CHECK(r.code==200 && nvsStr["wifi_ssid"]=="Open" && nvsStr["wifi_pass"]=="");
  printf("-- forget (empty ssid) clears the password, overrides sketch default\n");
  nvsStr["wifi_pass"]="secret"; r=post("ssid=&pass=zzz"); CHECK(r.code==200 && nvsStr["wifi_ssid"]=="" && nvsStr["wifi_pass"]=="");
  CHECK(savedStringSetting("wifi_ssid","FromSketch")=="");
  printf("-- AP password\n");
  r=post("appass=12345678"); CHECK(r.code==200 && nvsStr["ap_pass"]=="12345678");
  CHECK(status().find("\"appassSet\":1")!=std::string::npos);
  CHECK(status().find("12345678")==std::string::npos); // never sent back
  r=post("appass="); CHECK(r.code==200 && nvsStr["ap_pass"]=="");
  CHECK(status().find("\"appassSet\":0")!=std::string::npos);
  printf("-- sketch default AP password counts when nothing saved\n");
  nvsStr.erase("ap_pass"); apPassword="sketchpass"; CHECK(status().find("\"appassSet\":1")!=std::string::npos); apPassword="";
  printf("-- rejected\n");
  int w=nvsWrites; timerStarts=0;
  struct { const char*body; const char*msg; } bad[] = {
    {"appass=1234567","at least 8"}, {"appass=caf%C3%A9caf%C3%A9","plain letters"}, {"appass=abc%09defghi","plain letters"},
    {"appass=0123456789012345678901234567890123456789012345678901234567890123","63"}, {"appass=01234567890123456789012345678901234567890123456789012345678901%20%20","63"},
    {"ssid=012345678901234567890123456789012","32 bytes"}, {"ssid=a&pass=01234567890123456789012345678901234567890123456789012345678901234","64"},
    {"pass=12345678","needs a network name"}, {"foo=bar","No settings"}, {"pagepass=short","page password needs at least 8"}, {"pagepass=caf%C3%A9caf%C3%A9","page password can only"}, {"pagepass=0123456789012345678901234567890123456789012345678901234567890123","page password can't be longer"}, {"ssid=a%2","32 bytes"}, {"ssid=a%zz","32 bytes"}, {"ssid=a%00b","32 bytes"},
  };
  for(auto&b:bad){ r=post(b.body); bool ok=r.code==400 && r.body.find(b.msg)!=std::string::npos; CHECK(ok); if(!ok) printf("  %s -> %d %s\n",b.body,r.code,r.body.c_str()); }
  r=post(""); CHECK(r.code==400);
  r=post(std::string(512,'a')); CHECK(r.code==400);
  CHECK(nvsWrites==w && timerStarts==0);
  printf("-- limits accepted\n");
  r=post("ssid=01234567890123456789012345678901&pass=0123456789012345678901234567890123456789012345678901234567890123"); CHECK(r.code==200 && nvsStr["wifi_ssid"].size()==32 && nvsStr["wifi_pass"].size()==64);
  { std::string e; for(int i=0;i<32;i++) e+="%E2"; r=post("ssid="+e.substr(0,96)); CHECK(r.code==200 && nvsStr["wifi_ssid"].size()==32); }
  r=post("appass=012345678901234567890123456789012345678901234567890123456789%7E%20!"); printf("  63? %zu\n", nvsStr["ap_pass"].size()); CHECK(r.code==200 && nvsStr["ap_pass"].size()==63);
  printf("-- bad token\n"); w=nvsWrites; r=post("appass=", 0, "nope"); CHECK(r.code==403 && nvsWrites==w);
  printf("-- write failure\n"); nvsWriteFails=true; timerStarts=0; r=post("appass=abcdefgh"); CHECK(r.code==500 && timerStarts==0); nvsWriteFails=false;
  printf("-- status JSON with a nasty SSID, home and fallback modes\n");
  wifiHome="q\"uo\\te\x01\x7f\xe2\x82\xac</script>"; WiFi.m=WIFI_MODE_STA;
  st=status(); printf("%s\n",st.c_str()); CHECK(jsonValid(st)); CHECK(st.find("\"wifi\":\"home\"")!=std::string::npos);
  WiFi.m=WIFI_MODE_AP; wifiFallback=true; st=status(); CHECK(jsonValid(st) && st.find("\"wifi\":\"fallback\"")!=std::string::npos);
  { std::string worst(32,'"'); wifiHome=worst.c_str(); st=status(); CHECK(jsonValid(st)); printf("  worst-case status length %zu\n",st.size()); }
  { std::string worst(32,'\x01'); wifiHome=worst.c_str(); st=status(); CHECK(jsonValid(st)); printf("  worst-case status length %zu\n",st.size()); }
}

httpd_req_t upd(std::string body, const char*pw, int timeouts=0, size_t claimLen=0){ hasHdr=pw!=nullptr; hdrPw=pw?pw:""; httpd_req_t r{}; r.query=std::string("token=")+token; r.reqbody=body; r.content_len=claimLen?claimLen:body.size(); r.timeouts=timeouts; r.code=0; esp_err_t e=update_handler(&r); if(e!=ESP_OK && !r.code) r.code=-1; return r; }
void otaTests(){
  std::string fw(10000,'x'); fw[0]=(char)0xE9;
  printf("-- ota: password\n"); timerStarts=0;
  auto r=upd(fw,nullptr); CHECK(r.code==401 && r.body=="Wrong update password" && !Update.running);
  r=upd(fw,"s3cret-p"); CHECK(r.code==401); r=upd(fw,"s3cret-pwX"); CHECK(r.code==401); r=upd(fw,"S3CRET-PW"); CHECK(r.code==401);
  r=upd(fw,std::string(100,'a').c_str()); CHECK(r.code==401);
  { httpd_req_t q{}; q.query="token=bad"; hasHdr=true; hdrPw="s3cret-pw"; q.reqbody=fw; q.content_len=fw.size(); update_handler(&q); CHECK(q.code==403); }
  const char*saved=otaPassword; otaPassword=""; r=upd(fw,""); CHECK(r.code==401 && r.body.find("disabled")!=std::string::npos); otaPassword=saved;
  printf("-- ota: refused\n");
  r=upd("", "s3cret-pw"); CHECK(r.code==400 && r.body=="No firmware");
  r=upd(fw,"s3cret-pw",0,2000000); CHECK(r.code==400 && r.body=="Not Enough Space");
  std::string notfw(5000,'x'); r=upd(notfw,"s3cret-pw"); CHECK(r.code==500 && r.body.find("Magic")!=std::string::npos && Update.aborted && timerStarts==0);
  printf("-- ota: interrupted upload\n");
  r=upd(fw.substr(0,6000),"s3cret-pw",0,fw.size()); CHECK(r.code==-1 && Update.aborted && !Update.ended && timerStarts==0);
  printf("-- ota: too many timeouts\n");
  r=upd(fw,"s3cret-pw",4); CHECK(r.code==-1 && Update.aborted && timerStarts==0);
  CHECK(!updating); // A failed update lets the controllers drive again
  printf("-- ota: success, with 3 timeouts and the motors running\n");
  carcommand=1; actstate=fwd; motorsRunning=true;
  r=upd(fw,"s3cret-pw",3); CHECK(r.code==200 && r.body=="Updated, restarting" && Update.ended && !Update.aborted && Update.data==fw);
  CHECK(timerStarts==1 && lastTimerUs==1000000 && carcommand==5 && !motorsRunning);
  printf("-- ota: controllers ignored once an update is written\n");
  controllerDrive(true,false,false,false); CHECK(updating && !motorsRunning && carcommand==5 && !controllerDriving);
  updating=false; // For the tests below, as if restarted
  printf("-- rollback: not pending -> nothing\n");
  timerStarts=0; otaState=ESP_OTA_IMG_VALID; checkNewFirmware(); CHECK(!firmwarePending && timerStarts==0);
  status(); CHECK(markedValid==0);
  printf("-- rollback: pending -> 5 min timer, status confirms\n");
  otaState=ESP_OTA_IMG_PENDING_VERIFY; checkNewFirmware(); CHECK(firmwarePending && timerStarts==1 && lastTimerUs==300000000ULL);
  std::string st=status(); CHECK(markedValid==1 && !firmwarePending && timerStops==1);
  CHECK(st.find("\"firmware\":\"fedcba9876543210\",")!=std::string::npos && jsonValid(st));
  status(); CHECK(markedValid==1); lastTimerCb(nullptr); CHECK(markedInvalid==0); // timer firing late does nothing
  printf("-- rollback: pending, never confirmed -> timer rolls back\n");
  checkNewFirmware(); CHECK(firmwarePending); lastTimerCb(nullptr); CHECK(markedInvalid==1);
  printf("-- status needs the token before confirming\n");
  firmwarePending=true; { httpd_req_t q{}; q.query="token=nope"; status_handler(&q); } CHECK(firmwarePending);
}

static std::string b64(const std::string&in){ static const char*A="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; std::string o; unsigned v=0; int b=0;
  for(unsigned char c:in){ v=(v<<8)|c; b+=8; while(b>=6){ b-=6; o+=A[(v>>b)&63]; } } if(b){ o+=A[(v<<(6-b))&63]; } while(o.size()%4) o+='='; return o; }
httpd_req_t page(const char*uri, const char*auth){ hasAuth=auth!=nullptr; authHdr=auth?auth:""; respHdrs.clear(); httpd_req_t r{}; r.uri=uri; r.code=0; file_handler(&r); return r; }
void authTests(){
  printf("-- page password off: page served without asking\n");
  pagePass=""; auto r=page("/index.html",nullptr); CHECK(r.code==200 && r.body.find(token)!=std::string::npos && !respHdrs.count("WWW-Authenticate"));
  printf("-- page password set from the page: saved, applied now, no restart\n");
  timerStarts=0; nvsStr.erase("page_pass");
  auto s=post("pagepass=goodpass1"); CHECK(s.code==200 && s.body=="Saved" && timerStarts==0 && nvsStr["page_pass"]=="goodpass1" && pagePass=="goodpass1");
  CHECK(status().find("\"pagepassSet\":1")!=std::string::npos && status().find("goodpass1")==std::string::npos);
  CHECK(savedStringSetting("page_pass","")=="goodpass1");
  printf("-- asks, accepts any user name\n");
  r=page("/index.html",nullptr); CHECK(r.code==401 && respHdrs["WWW-Authenticate"]=="Basic realm=\"Scout32\", charset=\"UTF-8\"" && r.body.find(token)==std::string::npos);
  r=page("/index.html",("Basic "+b64("anyone:goodpass1")).c_str()); CHECK(r.code==200 && r.body.find(token)!=std::string::npos);
  r=page("/index.html",("Basic "+b64(":goodpass1")).c_str()); CHECK(r.code==200);
  struct { std::string h; } bad[] = { {"Basic "+b64("u:goodpass")}, {"Basic "+b64("u:goodpass12")}, {"Basic "+b64("u:GOODPASS1")}, {"Basic "+b64("goodpass1")},
    {"Bearer "+b64("u:goodpass1")}, {"basic "+b64("u:goodpass1")}, {"Basic !!!!"}, {"Basic "}, {"Basic "+b64("u:"+std::string(150,'x'))}, {"Basic "+b64("u:"+std::string(63,'g'))}, {""} };
  for(auto&b:bad){ r=page("/index.html",b.h.c_str()); CHECK(r.code==401); if(r.code!=401) printf("  accepted: %s\n",b.h.c_str()); }
  printf("-- colons in the password\n");
  post("pagepass=a%3Ab%3Acdefgh"); CHECK(pagePass=="a:b:cdefgh");
  r=page("/index.html",("Basic "+b64("me:a:b:cdefgh")).c_str()); CHECK(r.code==200);
  r=page("/index.html",("Basic "+b64("me:a:b")).c_str()); CHECK(r.code==401);
  printf("-- 63-character password\n");
  std::string p63(63,'z'); post("pagepass="+p63); CHECK(pagePass==p63.c_str());
  r=page("/index.html",("Basic "+b64("u:"+p63)).c_str()); CHECK(r.code==200);
  r=page("/index.html",("Basic "+b64("u:"+p63.substr(0,62))).c_str()); CHECK(r.code==401);
  printf("-- static files never ask\n");
  r=page("/app.js",nullptr); CHECK(r.code==200 && !respHdrs.count("WWW-Authenticate"));
  printf("-- with Wi-Fi changes it still restarts\n");
  timerStarts=0; s=post("pagepass=&appass=12345678"); CHECK(s.code==200 && s.body=="Saved, restarting" && timerStarts==1 && pagePass.length()==0);
  r=page("/index.html",nullptr); CHECK(r.code==200);
  CHECK(status().find("\"pagepassSet\":0")!=std::string::npos);
  printf("-- sketch default\n"); nvsStr.erase("page_pass"); CHECK(savedStringSetting("page_pass","sketchpw1")=="sketchpw1");
}

// Signed motor drive as setMotors() wrote it: forward pin PWM, reverse pin high means inverted PWM
static int motor(int fwdPin, int revPin){ int pwm=pins[fwdPin]; return pins[1000+revPin] ? pwm-65536 : pwm; }
static int L(){ return motor(MotorLeftForward, MotorLeftReverse); }
static int R(){ return motor(MotorRightForward, MotorRightReverse); }
void controllerTests(){
  printf("-- controllers: driving\n");
  boot(); ctl("speed","8"); ctl("trim","0"); now=100000; heartbeat=now; controllerDriving=false;
  int sp=speed;
  controllerDrive(true,false,false,false);
  CHECK(carcommand==1 && actstate==fwd && controllerDriving && L()==sp && R()==sp);
  controllerDrive(true,false,true,false); // arc left
  CHECK(carcommand==3 && actstate==fwd && L()==(int)(.33*sp) && R()==sp);
  controllerDrive(false,false,true,false); // pivot left
  CHECK(carcommand==3 && actstate==stp && L()==(int)(-.75*sp) && R()==(int)(.75*sp));
  controllerDrive(false,true,false,true); // back, right
  CHECK(carcommand==4 && actstate==rev && L()==-sp && R()==(int)(-.33*sp));
  controllerDrive(false,false,false,false);
  CHECK(carcommand==5 && actstate==stp && !motorsRunning && !controllerDriving && L()==0 && R()==0);
  controllerDrive(true,true,false,false); // opposite directions cancel: stays stopped
  CHECK(carcommand==5 && !motorsRunning && !controllerDriving);
  controllerDrive(true,false,true,true); // left and right cancel: straight
  CHECK(carcommand==1 && L()==sp && R()==sp);
  controllerDrive(true,true,true,true); // all cancel: stops
  CHECK(carcommand==5 && !motorsRunning && !controllerDriving);

  printf("-- controllers: failsafe\n");
  controllerDrive(true,false,false,false); now+=60000; checkFailsafe();
  CHECK(carcommand==1 && motorsRunning); // the controller drives, no messages needed
  controllerDisconnected();
  CHECK(carcommand==5 && !motorsRunning && !controllerDriving);
  controllerDisconnected(); CHECK(carcommand==5); // harmless when not driving

  printf("-- controllers: the page\n");
  controllerDrive(true,false,false,false);
  CHECK(ctl("car","5").code==200 && carcommand==5 && !motorsRunning && !controllerDriving); // the page stops it
  heartbeat=now; controllerDrive(true,false,false,false);
  CHECK(ctl("car","2").code==200 && carcommand==2 && !controllerDriving); // the page takes over
  now+=5000; checkFailsafe(); CHECK(carcommand==5 && !motorsRunning); // ... and the failsafe applies again
  CHECK(ctl("car","1").code==200 && carcommand==1);
  controllerDrive(false,false,false,false); CHECK(carcommand==1 && motorsRunning); // a controller letting go leaves the page's command
  controllerDisconnected(); CHECK(carcommand==1 && motorsRunning); // and so does one disconnecting
  ctl("car","5");

  printf("-- controllers: pairing commands\n");
  int w=nvsWrites; pairCalls=forgetCalls=0;
  CHECK(ctl("controller","1").code==200 && pairCalls==1 && forgetCalls==0);
  CHECK(ctl("controller","0").code==200 && pairCalls==1 && forgetCalls==1);
  CHECK(nvsWrites==w && nvs.count("controller")==0); // not a setting
  CHECK(ctl("controller","1","bad").code==403 && pairCalls==1); // needs the token
  btUp=false; CHECK(ctl("controller","1").code==500 && ctl("controller","0").code==500); btUp=true;

  printf("-- controllers: status\n");
  std::string st=status(); CHECK(st.find(",\"controllers\":[],\"pairing\":0,\"flash\"")!=std::string::npos);
  ctlNames={"","8BitDo Zero 2 gamepad"}; pairLeft=42; st=status(); printf("%s\n",st.c_str());
  CHECK(st.find(",\"controllers\":[{\"name\":\"8BitDo Zero 2 gamepad\"}],\"pairing\":42,")!=std::string::npos && jsonValid(st)); // not measured yet
  ctlSignals={127,-58}; st=status(); CHECK(st.find(",\"controllers\":[{\"name\":\"8BitDo Zero 2 gamepad\",\"rssi\":-58}],")!=std::string::npos && jsonValid(st));
  ctlSignals={-128,0};
  ctlNames={"A \"q\" \\b","C"}; st=status(); CHECK(st.find("\"controllers\":[{\"name\":\"A \\\"q\\\" \\\\b\",\"rssi\":-128},{\"name\":\"C\",\"rssi\":0}]")!=std::string::npos && jsonValid(st));
  // Worst case: both names 47 quotes, long network name with quotes
  ctlNames={std::string(47,'\x03'),std::string(47,'\x01')}; wifiHome=String(std::string(32,'\x02').c_str());
  st=status(); CHECK(jsonValid(st)); printf("worst case status: %zu bytes\n", st.size()); CHECK(st.size()<1536);
  ctlNames={"",""}; pairLeft=0; wifiHome="";
  printf("-- controllers: not built in\n");
  ctlBuilt=false; st=status(); printf("%s\n",st.c_str());
  CHECK(st.find("controllers")==std::string::npos && st.find("pairing")==std::string::npos && st.find(",\"flash\":")!=std::string::npos && jsonValid(st));
  ctlBuilt=true;
}

void healthTests(){
  printf("-- health\n");
  boot(); now=3723000; std::string st=status(); printf("%s\n", st.c_str());
  CHECK(jsonValid(st) && st.find("\"uptime\":3723,\"reset\":\"power on\",\"heap\":50000,\"heapMin\":40000,\"heapBlock\":30000,")!=std::string::npos);
  CHECK(st.find("psram")==std::string::npos && st.find("rssi")==std::string::npos && st.find("\"driving\":\"stopped\"")!=std::string::npos);
  havePsram=true; resetWhy=ESP_RST_TASK_WDT; st=status(); CHECK(st.find("\"psram\":4000000,")!=std::string::npos && st.find("\"reset\":\"watchdog\"")!=std::string::npos);
  resetWhy=ESP_RST_PANIC; CHECK(status().find("\"reset\":\"crash\"")!=std::string::npos);
  resetWhy=ESP_RST_SW; CHECK(status().find("\"reset\":\"restart\"")!=std::string::npos);
  resetWhy=ESP_RST_UNKNOWN; CHECK(status().find("\"reset\":\"other\"")!=std::string::npos);
  WiFi.m=WIFI_MODE_STA; CHECK(status().find("rssi")==std::string::npos); // joining, not connected yet
  WiFi.conn=true; WiFi.rssi=-67; st=status(); CHECK(st.find("\"rssi\":-67,")!=std::string::npos && jsonValid(st));
  WiFi.m=WIFI_MODE_AP; WiFi.conn=false;
  ctl("speed","8"); ctl("car","1"); CHECK(status().find("\"driving\":\"page\"")!=std::string::npos);
  controllerDrive(false,true,false,false); CHECK(status().find("\"driving\":\"controller\"")!=std::string::npos);
  controllerDrive(false,false,false,false); CHECK(status().find("\"driving\":\"stopped\"")!=std::string::npos);
  ctl("speed","0"); ctl("car","1"); CHECK(status().find("\"driving\":\"stopped\"")!=std::string::npos); // speed 0: the motors don't run
  ctl("car","5"); ctl("speed","8"); havePsram=false; resetWhy=ESP_RST_POWERON; now=0;
  printf("-- live stats\n");
  st=status(); CHECK(st.find("temp")==std::string::npos && st.find("\"cpu\":[0,0],\"fps\":0.0,\"video\":0,")!=std::string::npos); // no sample yet, no sensor
  CHECK(st.find("\"channel\":6,\"clients\":0,")!=std::string::npos);
  WiFi.m=WIFI_MODE_STA; CHECK(status().find("clients")==std::string::npos); WiFi.m=WIFI_MODE_AP;
  // First sample: temperature only. Idle counters and the timer near their wrap-around.
  usNow=0xFFFFFFFFull-400000; idleUs[0]=0xFFFFFF00u; idleUs[1]=1000; framesSent=0xFFFFFFF0u; videoBytes=0xFFFFF000u; chipTemp=61.25f;
  sampleStats(); st=status(); printf("%s\n", st.c_str());
  CHECK(st.find("\"temp\":61.2,\"tempMax\":61.2,\"cpu\":[0,0],\"fps\":0.0,")!=std::string::npos && jsonValid(st));
  usNow+=500000; chipTemp=90; sampleStats(); CHECK(status().find("\"temp\":61.2,")!=std::string::npos); // under a second: no new sample
  // 1.25 s later, across the wrap: core 0 idle 1 s (20 % load), core 1 idle 0 (100 %), 25 frames, 125000 bytes
  usNow+=750000; idleUs[0]+=1000000; framesSent+=25; videoBytes+=125000; chipTemp=58.0f;
  sampleStats(); st=status(); printf("%s\n", st.c_str());
  CHECK(st.find("\"temp\":58.0,\"tempMax\":61.2,\"cpu\":[20,100],\"fps\":20.0,\"video\":100000,")!=std::string::npos && jsonValid(st));
  usNow+=1000000; idleUs[0]+=1500000; idleUs[1]+=1000000; chipTemp=70; sampleStats(); // idle longer than elapsed (rounding): 0 %, not negative
  CHECK(status().find("\"temp\":70.0,\"tempMax\":70.0,\"cpu\":[0,0],\"fps\":0.0,\"video\":0,")!=std::string::npos);
  printf("-- failsafe stops counted\n");
  boot(); unsigned s0=failsafeStops; now=200000; heartbeat=now; ctl("car","1"); now+=5000; checkFailsafe(); checkFailsafe();
  CHECK(failsafeStops==s0+1 && status().find("\"stops\":"+std::to_string(s0+1))!=std::string::npos);
  now=0;
}

// A WebSocket from the page. Like the real server, the handler only sees its messages, not the handshake: the
// first one must be the token. Returning an error closes it.
struct Socket { void *ctx=nullptr; httpd_free_ctx_fn_t freeCtx=nullptr; };
static esp_err_t wsSend(Socket &so, std::string text, int type=HTTPD_WS_TYPE_TEXT){ httpd_req_t r{}; r.method=-1; r.sess_ctx=so.ctx; r.free_ctx=so.freeCtx;
  r.wstype=type; r.wsdata=text; esp_err_t e=ws_handler(&r); so.ctx=r.sess_ctx; so.freeCtx=r.free_ctx; return e; }
static esp_err_t wsOpen(Socket &so, const char *tok=nullptr){ return wsSend(so, std::string("token ")+(tok?tok:token)); }
static void wsClose(Socket &so){ if(so.ctx){ if(so.freeCtx) so.freeCtx(so.ctx); else free(so.ctx); } so.ctx=nullptr; }
void socketTests(){
  printf("-- websocket: the token comes first\n");
  boot(); ctl("speed","8"); ctl("trim","0"); now=300000; heartbeat=0; controllerDriving=false;
  { httpd_req_t r{}; r.method=HTTP_GET; CHECK(ws_handler(&r)==ESP_OK && !r.sess_ctx); } // a handshake call, if a server makes one: nothing
  Socket bad; CHECK(wsOpen(bad,"ffffffffffffffffffffffffffffffff")==ESP_FAIL && !bad.ctx);
  Socket shortTok; CHECK(wsOpen(shortTok,"0123456789abcdef0123456789abcde")==ESP_FAIL && !shortTok.ctx);
  Socket longTok; CHECK(wsOpen(longTok,"0123456789abcdef0123456789abcdef0")==ESP_FAIL && !longTok.ctx);
  Socket empty; CHECK(wsOpen(empty,"")==ESP_FAIL && !empty.ctx);
  Socket early; CHECK(wsSend(early,"car 1")==ESP_FAIL && !early.ctx && carcommand==5 && !motorsRunning); // no command before the token
  Socket bin; CHECK(wsSend(bin,std::string("token ")+token,HTTPD_WS_TYPE_BINARY)==ESP_OK && !bin.ctx);  // binary: ignored
  Socket a, b; CHECK(wsOpen(a)==ESP_OK && a.ctx && a.freeCtx && wsOpen(b)==ESP_OK && b.ctx && b.ctx!=a.ctx);
  printf("-- websocket: drive commands\n");
  int sp=speed;
  CHECK(wsSend(a,"car 1")==ESP_OK && carcommand==1 && L()==sp && R()==sp && heartbeat==now && pageDriver==a.ctx);
  CHECK(wsSend(a,"car 3")==ESP_OK && carcommand==3 && L()==(int)(.33*sp));
  CHECK(wsSend(a,"car 5")==ESP_OK && carcommand==5 && !motorsRunning);
  CHECK(wsSend(a,"car 1",HTTPD_WS_TYPE_BINARY)==ESP_OK && carcommand==5); // binary: ignored
  CHECK(wsSend(a,"speed 2")==ESP_OK && carcommand==5 && speed==sp);      // not a drive command: ignored
  CHECK(wsSend(a,"car 1"+std::string(50,' '))==ESP_FAIL && carcommand==5); // too long: closes it
  controllerDrive(true,false,false,false); CHECK(controllerDriving);
  CHECK(wsSend(a,"car 2")==ESP_OK && carcommand==2 && !controllerDriving); // the page takes over, as over HTTP
  printf("-- websocket: closing the page that drives stops\n");
  wsSend(b,"car 1"); CHECK(pageDriver==b.ctx && motorsRunning);
  wsClose(a); CHECK(carcommand==1 && motorsRunning);                       // not the one driving
  wsClose(b); CHECK(carcommand==5 && !motorsRunning && pageDriver==nullptr);
  printf("-- websocket: not when something else drives now\n");
  Socket c; wsOpen(c); wsSend(c,"car 1"); ctl("car","1"); CHECK(pageDriver==nullptr);
  wsClose(c); CHECK(carcommand==1 && motorsRunning);                       // HTTP drove last
  ctl("car","5");
  Socket d; wsOpen(d); wsSend(d,"car 1"); controllerDrive(false,true,false,false); CHECK(controllerDriving);
  wsClose(d); CHECK(carcommand==2 && motorsRunning);                       // a controller drives
  controllerDrive(false,false,false,false);
  Socket e; wsOpen(e); wsSend(e,"car 1"); wsSend(e,"car 5"); wsClose(e); CHECK(carcommand==5 && !motorsRunning); // already stopped
  printf("-- websocket: the failsafe still applies\n");
  Socket f; wsOpen(f); wsSend(f,"car 1"); now+=5000; checkFailsafe(); CHECK(carcommand==5 && !motorsRunning);
  wsClose(f); now=0;
}
