#include <algorithm>
#include "ui/http_ui.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pedal {

bool UiServer::start(int port, int w, int h, int switches, std::string* err) {
  if (th_.joinable()) return true;
  w_ = w;
  h_ = h;
  switches_ = switches;
  listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listenFd_ < 0) {
    if (err) *err = "cannot create socket";
    return false;
  }
  int one = 1;
  ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a;
  std::memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // local machine only
  a.sin_port = htons(static_cast<uint16_t>(port));
  if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listenFd_, 8) != 0) {
    if (err) *err = "cannot listen on 127.0.0.1:" + std::to_string(port) + " (is it already in use?)";
    ::close(listenFd_);
    listenFd_ = -1;
    return false;
  }
  socklen_t len = sizeof a;
  ::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&a), &len);
  port_ = ntohs(a.sin_port);  // port 0 picks a free one
  stop_ = false;
  th_ = std::thread([this] { serve(); });
  return true;
}

void UiServer::stop() {
  stop_ = true;
  if (th_.joinable()) th_.join();
  if (listenFd_ >= 0) {
    ::close(listenFd_);
    listenFd_ = -1;
  }
}

void UiServer::setFrame(std::vector<uint8_t> png) {
  std::lock_guard<std::mutex> g(m_);
  frame_ = std::move(png);
}

void UiServer::setStateJson(std::string json) {
  std::lock_guard<std::mutex> g(m_);
  stateJson_ = std::move(json);
}

bool UiServer::popEvent(UiEvent& e) {
  std::lock_guard<std::mutex> g(m_);
  if (events_.empty()) return false;
  e = events_.front();
  events_.erase(events_.begin());
  return true;
}

void UiServer::serve() {
  while (!stop_) {
    pollfd p{listenFd_, POLLIN, 0};
    if (::poll(&p, 1, 100) <= 0) continue;
    const int fd = ::accept(listenFd_, nullptr, nullptr);
    if (fd < 0) continue;
    int nosig = 1;
#ifdef SO_NOSIGPIPE
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof nosig);
#endif
    (void)nosig;
    timeval tv{2, 0};  // never let a stalled client hold the server
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    handle(fd);
    ::close(fd);
  }
}

static void sendAll(int fd, const void* d, size_t n) {
  const char* p = static_cast<const char*>(d);
  while (n > 0) {
    #ifdef MSG_NOSIGNAL
    const ssize_t k = ::send(fd, p, n, MSG_NOSIGNAL);
#else
    const ssize_t k = ::send(fd, p, n, 0);
#endif
    if (k <= 0) return;
    p += k;
    n -= static_cast<size_t>(k);
  }
}

static void reply(int fd, int code, const char* type, const std::string& body, const char* extra = "") {
  char h[256];
  const char* msg = code == 200 ? "OK" : code == 204 ? "No Content" : "Not Found";
  std::snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n%s\r\n", code, msg, type, body.size(), extra);
  sendAll(fd, h, std::strlen(h));
  if (!body.empty()) sendAll(fd, body.data(), body.size());
}

static std::string queryValue(const std::string& q, const char* key) {
  const std::string k = std::string(key) + "=";
  size_t i = 0;
  while (i < q.size()) {
    const size_t e = q.find('&', i);
    const std::string part = q.substr(i, e == std::string::npos ? std::string::npos : e - i);
    if (part.compare(0, k.size(), k) == 0) return part.substr(k.size());
    if (e == std::string::npos) break;
    i = e + 1;
  }
  return "";
}

void UiServer::handle(int fd) {
  char buf[2048];
  const ssize_t n = ::recv(fd, buf, sizeof buf - 1, 0);
  if (n <= 0) return;
  buf[n] = 0;
  std::string line(buf, std::strcspn(buf, "\r\n"));
  if (line.compare(0, 4, "GET ") != 0) return reply(fd, 404, "text/plain", "not found");
  std::string path = line.substr(4, line.find(' ', 4) - 4), query;
  const size_t qm = path.find('?');
  if (qm != std::string::npos) {
    query = path.substr(qm + 1);
    path = path.substr(0, qm);
  }
  if (path == "/") return reply(fd, 200, "text/html; charset=utf-8", html());
  if (path == "/screen.png") {
    std::vector<uint8_t> f;
    {
      std::lock_guard<std::mutex> g(m_);
      f = frame_;
    }
    if (f.empty()) return reply(fd, 404, "text/plain", "no frame yet");
    return reply(fd, 200, "image/png", std::string(f.begin(), f.end()));
  }
  if (path == "/tap") {
    UiEvent e;
    e.kind = UiEvent::Tap;
    e.x = static_cast<float>(std::atof(queryValue(query, "x").c_str()));
    e.y = static_cast<float>(std::atof(queryValue(query, "y").c_str()));
    std::lock_guard<std::mutex> g(m_);
    if (events_.size() < 64) events_.push_back(e);
    return reply(fd, 204, "text/plain", "");
  }
  if (path == "/ptr") {  // pointer down / move / up from the browser, for gestures
    UiEvent e;
    e.kind = UiEvent::Pointer;
    const std::string k = queryValue(query, "k");
    if (k == "down") e.pointerKind = 0;
    else if (k == "move") e.pointerKind = 1;
    else if (k == "up") e.pointerKind = 2;
    else return reply(fd, 404, "text/plain", "bad pointer kind");
    e.x = static_cast<float>(std::atof(queryValue(query, "x").c_str()));
    e.y = static_cast<float>(std::atof(queryValue(query, "y").c_str()));
    std::lock_guard<std::mutex> g(m_);
    if (events_.size() < 256 || e.pointerKind != 1) events_.push_back(e);  // drop moves, never down/up, when flooded
    return reply(fd, 204, "text/plain", "");
  }
  if (path == "/state") {
    std::string j;
    {
      std::lock_guard<std::mutex> g(m_);
      j = stateJson_;
    }
    return reply(fd, 200, "application/json", j);
  }
  if (path == "/turn") {  // a front-panel knob turned in the browser: knob1..knob4, d = detents (+/-)
    UiEvent e;
    e.kind = UiEvent::Turn;
    e.source = queryValue(query, "src");
    e.detents = std::atoi(queryValue(query, "d").c_str());
    const bool ok = e.source.size() == 5 && e.source.compare(0, 4, "knob") == 0 && e.source[4] >= '1' && e.source[4] <= '4' && e.detents != 0;
    if (!ok) return reply(fd, 404, "text/plain", "bad knob");
    e.detents = std::max(-8, std::min(8, e.detents));
    std::lock_guard<std::mutex> g(m_);
    if (events_.size() < 64) events_.push_back(e);
    return reply(fd, 204, "text/plain", "");
  }
  if (path == "/press") {
    UiEvent e;
    e.kind = UiEvent::Press;
    e.source = queryValue(query, "src");
    // accept only fs1..fs10 so nothing else can be injected through the URL
    bool ok = e.source.size() >= 3 && e.source.compare(0, 2, "fs") == 0;
    for (size_t i = 2; i < e.source.size(); ++i) ok = ok && std::isdigit(static_cast<unsigned char>(e.source[i]));
    if (!ok) return reply(fd, 404, "text/plain", "bad switch");
    std::lock_guard<std::mutex> g(m_);
    if (events_.size() < 64) events_.push_back(e);
    return reply(fd, 204, "text/plain", "");
  }
  reply(fd, 404, "text/plain", "not found");
}

std::string UiServer::html() const {
  static const char* kPage = R"HTML(<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>Pedal</title>
<style>
:root{--amber:#f5a524;--teal:#26c6be;--red:#ef5350;--green:#66bb6a;--blue:#64a0ff;--purple:#ab7df0;--white:#e8ecf1;--grey:#7d8794}
html,body{margin:0;background:#0a0c0f;color:#9aa4b2;font:13px -apple-system,Inter,'Segoe UI',sans-serif;user-select:none;-webkit-user-select:none}
#wrap{display:flex;justify-content:center;padding:18px 0 40px}
#stage{width:1160px;transform-origin:top center}
.pedal{position:relative;border-radius:30px;padding:34px 40px 40px;background:linear-gradient(180deg,#2b3038 0%,#1d2127 55%,#171a1f 100%);
 box-shadow:0 30px 60px #000c,inset 0 1px 0 #ffffff22,inset 0 -2px 0 #0008,inset 0 0 0 2px #0b0d10}
.pedal:before{content:"";position:absolute;inset:6px;border-radius:25px;border:1px solid #ffffff10;pointer-events:none}
.screw{position:absolute;width:14px;height:14px;border-radius:50%;background:radial-gradient(circle at 35% 30%,#9aa3ad,#3a4048 60%,#1a1d21);box-shadow:0 1px 2px #000}
.screw:after{content:"";position:absolute;left:2px;right:2px;top:6px;height:2px;background:#15181c;transform:rotate(35deg)}
.brand{position:absolute;left:44px;top:12px;font-weight:700;letter-spacing:.35em;font-size:10px;color:#6b7480}
.mode{position:absolute;right:44px;top:12px;font-size:10px;letter-spacing:.2em;color:#6b7480;text-transform:uppercase}
.top{display:grid;grid-template-columns:170px 1fr 170px;gap:20px;align-items:center}
.knobs{display:grid;grid-template-columns:1fr 1fr;gap:6px 0;justify-items:center}
.knob{width:80px;text-align:center;touch-action:none;cursor:ns-resize}
.knob svg{display:block;margin:0 auto}
.knob .nm{margin:4px -14px 0;font-size:9px;letter-spacing:.08em;text-transform:uppercase;color:#aab3bf;height:13px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.knob .vl{font-size:10px;color:#6b7480;height:12px}
.bezel{background:#06080a;border-radius:16px;padding:14px;box-shadow:inset 0 0 0 1px #000,inset 0 3px 12px #000,0 1px 0 #ffffff1a}
#s{display:block;width:100%;aspect-ratio:@W@/@H@;border-radius:6px;cursor:pointer;touch-action:none;background:#000}
.fsrow{display:grid;grid-template-columns:repeat(5,1fr);gap:22px;margin-top:26px}
.fs{text-align:center}
.strip{height:40px;border-radius:6px;background:#04080a;border:1px solid #000;box-shadow:inset 0 0 0 1px #1d2a30,0 1px 0 #ffffff14;display:flex;align-items:center;justify-content:center;
 font:700 15px 'SF Mono',Menlo,Consolas,monospace;letter-spacing:.06em;color:var(--grey);overflow:hidden;position:relative}
.strip:after{content:"";position:absolute;left:0;right:0;top:0;height:50%;background:linear-gradient(#ffffff0d,#0000)}
.led{height:7px;margin:9px 14px 10px;border-radius:4px;background:#101316;box-shadow:inset 0 0 0 1px #000}
.led.on{background:var(--c);box-shadow:0 0 12px 1px var(--c),inset 0 0 0 1px #0006}
.sw{width:76px;height:76px;margin:0 auto;border-radius:50%;cursor:pointer;background:radial-gradient(circle at 38% 30%,#d5dbe2,#8d96a1 38%,#4a515a 72%,#2a2f35);
 box-shadow:0 6px 10px #000b,inset 0 -3px 5px #0006,0 0 0 5px #15181c,0 0 0 6px #ffffff12;position:relative}
.sw:after{content:"";position:absolute;inset:14px;border-radius:50%;background:radial-gradient(circle at 40% 35%,#c4cbd3,#6c747e 70%);box-shadow:inset 0 1px 2px #fff6,inset 0 -2px 3px #0005}
.sw:active{transform:translateY(2px);box-shadow:0 2px 4px #000b,inset 0 -2px 4px #0007,0 0 0 5px #15181c,0 0 0 6px #ffffff12}
.num{margin-top:8px;font-size:10px;letter-spacing:.16em;color:#59626d}
.foot{text-align:center;margin-top:14px;color:#59626d;font-size:12px}
</style>
<div id=wrap><div id=stage><div class=pedal>
<i class=screw style="left:14px;top:14px"></i><i class=screw style="right:14px;top:14px"></i><i class=screw style="left:14px;bottom:14px"></i><i class=screw style="right:14px;bottom:14px"></i>
<div class=brand>PEDAL</div><div class=mode id=mode></div>
<div class=top>
 <div class=knobs id=kl></div>
 <div class=bezel><img id=s src=/screen.png alt=screen></div>
 <div class=knobs id=kr></div>
</div>
<div class=fsrow id=r2></div>
<div class=fsrow id=r1></div>
</div>
<div class=foot>Click the screen to tap, hold to long-press, drag to swipe. Drag a knob up or down to turn it. Click a footswitch to press it.</div>
</div></div>
<script>
const COL={amber:'#f5a524',teal:'#26c6be',red:'#ef5350',green:'#66bb6a',blue:'#64a0ff',purple:'#ab7df0',white:'#e8ecf1',grey:'#7d8794',orange:'#ff8a3d',pink:'#f06292',yellow:'#ffd54f',cyan:'#4dd0e1'};
const col=n=>COL[n]||COL.grey;
const $=id=>document.getElementById(id);
// ---- build the faceplate
function knobSvg(i){const id='k'+i;return `<div class=knob id=${id}><svg width=76 height=76 viewBox="-38 -38 76 76">
<circle r=34 fill=#101316 /><circle r=33 fill=none stroke=#000 stroke-width=2 />
<path id=${id}t d="" fill=none stroke=#2a3038 stroke-width=4 stroke-linecap=round />
<path id=${id}a d="" fill=none stroke=var(--amber) stroke-width=4 stroke-linecap=round />
<g id=${id}g><circle r=22 fill=url(#kg) /><circle r=22 fill=none stroke=#0008 />
<g stroke=#0006 stroke-width=1>${Array.from({length:24},(_,j)=>`<line x1=0 y1=-22 x2=0 y2=-19 transform="rotate(${j*15})" />`).join('')}</g>
<rect x=-2 y=-20 width=4 height=11 rx=2 fill=#f5f7fa /></g>
<defs><radialGradient id=kg cx=.38 cy=.3><stop offset=0 stop-color=#6e7782 /><stop offset=.6 stop-color=#2f353c /><stop offset=1 stop-color=#1a1e23 /></radialGradient></defs></svg>
<div class=nm id=${id}n>-</div><div class=vl id=${id}v></div></div>`}
$('kl').innerHTML=knobSvg(1)+knobSvg(2);$('kr').innerHTML=knobSvg(3)+knobSvg(4);
function fsCell(n){return `<div class=fs><div class=strip id=st${n}>FS${n}</div><div class=led id=ld${n}></div><div class=sw id=sw${n} onclick="fetch('/press?src=fs${n}')"></div><div class=num>FS${n}</div></div>`}
$('r2').innerHTML=[6,7,8,9,10].map(fsCell).join('');$('r1').innerHTML=[1,2,3,4,5].map(fsCell).join('');
// ---- knobs: drag to turn
function arc(r,a0,a1){const p=a=>[r*Math.sin(a*Math.PI/180),-r*Math.cos(a*Math.PI/180)];const [x0,y0]=p(a0),[x1,y1]=p(a1);return `M${x0.toFixed(2)} ${y0.toFixed(2)} A${r} ${r} 0 ${a1-a0>180?1:0} 1 ${x1.toFixed(2)} ${y1.toFixed(2)}`}
for(let i=1;i<=4;i++){const el=$('k'+i);let y0=null;
 el.onpointerdown=e=>{y0=e.clientY;el.setPointerCapture(e.pointerId)};
 el.onpointermove=e=>{if(y0===null)return;const d=Math.trunc((y0-e.clientY)/6);if(d){y0=e.clientY;fetch('/turn?src=knob'+i+'&d='+d)}};
 el.onpointerup=el.onpointercancel=()=>{y0=null};
 el.onwheel=e=>{e.preventDefault();fetch('/turn?src=knob'+i+'&d='+(e.deltaY<0?1:-1))};}
function setKnob(i,k){const norm=k&&k.norm!=null?k.norm:0,has=k&&k.label;const id='k'+i;
 $(id+'t').setAttribute('d',arc(30,-135,135));
 const a=-135+270*Math.max(0,Math.min(1,norm));$(id+'a').setAttribute('d',has&&norm>0.002?arc(30,-135,a):'');
 $(id+'g').setAttribute('transform','rotate('+a+')');
 $(id+'n').textContent=has?k.label:'-';$(id+'v').textContent=has&&k.text?k.text:''}
// ---- poll state
function apply(st){
 $('mode').textContent=(st.preset||'')+(st.scene?'  /  '+st.scene:'');
 for(let n=1;n<=10;n++){const f=(st.fs||{})[n]||{},c=col(f.color);
  const s=$('st'+n);s.textContent=f.label||'';s.style.color=f.label?c:'#59626d';s.style.textShadow=f.label&&f.led?'0 0 8px '+c:'none';
  const l=$('ld'+n);l.className='led'+(f.led?' on':'');l.style.setProperty('--c',c)}
 for(let i=1;i<=4;i++)setKnob(i,(st.knobs||{})[i])}
const S=$('s');
setInterval(()=>{const i=new Image();i.onload=()=>{S.src=i.src};i.src='/screen.png?'+Date.now()},150);
setInterval(()=>fetch('/state').then(r=>r.json()).then(apply).catch(()=>{}),150);
// ---- screen pointer
let dn=false,lt=0;
const P=(k,e)=>{const r=S.getBoundingClientRect();fetch('/ptr?k='+k+'&x='+((e.clientX-r.left)*@W@/r.width)+'&y='+((e.clientY-r.top)*@H@/r.height))};
S.onpointerdown=e=>{e.preventDefault();dn=true;S.setPointerCapture(e.pointerId);P('down',e)};
S.onpointermove=e=>{if(dn&&Date.now()-lt>25){lt=Date.now();P('move',e)}};
S.onpointerup=e=>{if(dn){dn=false;P('up',e)}};S.onpointercancel=e=>{if(dn){dn=false;P('up',e)}};S.ondragstart=e=>e.preventDefault();
// ---- fit the faceplate to the window
function fit(){const sc=Math.min(1,(innerWidth-16)/1160);$('stage').style.transform='scale('+sc+')';$('stage').style.marginBottom=(-(1-sc)*$('stage').offsetHeight)+'px'}
addEventListener('resize',fit);fit();
</script>)HTML";
  std::string page = kPage;
  auto rep = [&](const std::string& k, const std::string& v) {
    for (size_t i = page.find(k); i != std::string::npos; i = page.find(k, i + v.size())) page.replace(i, k.size(), v);
  };
  rep("@W@", std::to_string(w_));
  rep("@H@", std::to_string(h_));
  return page;
}

}  // namespace pedal
