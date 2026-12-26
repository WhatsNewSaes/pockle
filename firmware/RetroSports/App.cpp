#include <Arduino.h>
#include <WiFi.h>
#include <esp_netif.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <Wire.h>
#include <esp_netif_sntp.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include <sys/time.h>
#include <atomic>
#include <mutex>
#include "Core.h"
#include "ScoreJson.h"
#include "Render.h"
#include "EPD_3in97.h"
#include "Certificates.h"
#include "Portal.h"
#include "NetworkBody.h"
#include "Audio.h"
#include "Voice.h"
#include <mbedtls/base64.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <nvs.h>
#include <miniz.h> // ESP32-S3 ROM inflater (esp_rom/include)
#include <functional>
#include "Version.h"
using namespace retro;
static UI ui;
static GFXcanvas1 canvas(800,480);
static Renderer renderer(canvas);
static Preferences prefs;
static WebServer server(80);
static DNSServer dns;
static QueueHandle_t inputQueue,requestQueue,resultQueue;
static bool dirty=true,fsOK=false,requestBusy=false,followToday=true;
static uint32_t nextFetch=0,apStarted=0,connectedAt=0,lastRtcWrite=0,nextReconnect=0,reconnectDelay=5000;
static uint32_t offlineAt=0;static const uint32_t WIFI_PROMPT_MS=20000; // the launcher's CONNECT TO WI-FI button waits this long after a boot or a dropout, so a saved network joining does not flash it
static int backgroundLeague=0,partialCount=0;
// Display pipeline: the panel refreshes in the background while input keeps
// flowing; `shown` mirrors the frame last sent so identical frames are skipped.
static uint8_t* shown=nullptr;
static bool panelPending=false;
static uint32_t panelStartedAt=0,lastKeyAt=0,lastFullRefresh=0,detailFetchedAt=0;
static String lastDateSaved;
// Voice: the OpenRouter key lives in NVS (set through the setup page or USB), never in source.
static String voiceKey,ttsVoice="alloy";
static QueueHandle_t voiceQueue;
static uint32_t voiceDemoRelease=0;
static bool voiceRecorded=false,speakReplies=true,darkMode=false,nightSleep=true;
static int lastSleepDay=-1; // yday of the last automatic bedtime, so a BOOT wake at night stays awake
// Idle sleep: after IDLE_MS without a press the page is left on the panel behind an
// "asleep" banner and the board deep-sleeps; any button wakes it, and a timer wakes it
// every REFRESH_S to refresh that page and sleep again. State survives in RTC memory.
static const uint32_t IDLE_MS=10*60*1000UL;static const int REFRESH_S=15*60;
RTC_DATA_ATTR static int rtcTab=0;RTC_DATA_ATTR static int rtcSleeps=0;RTC_DATA_ATTR static int rtcSelfHeal=0; // set before a self-heal restart so the boot keeps the tab
static int connFails=0; // fetches in a row that never connected (http<=0): two of them with little contiguous RAM left means TLS is starved
static bool refreshWake=false;static int refreshPending=0,refreshMaskBits=0;static uint32_t refreshStarted=0;
// While awake, a league is polled every minute only if it has a game on; idle leagues wait 15 minutes.
static bool leagueLive[LEAGUES]={};static uint32_t leagueFetched[LEAGUES]={};static bool leagueMore[LEAGUES]={};static int fetchFails=0;static const uint32_t IDLE_POLL_MS=15*60*1000UL;
static volatile uint8_t upcomingForce=0; // leagues whose schedule the next fetch must refresh (a manual refresh asks for all of them)
static constexpr uint8_t ALL_LEAGUES=(1<<LEAGUES)-1;
static int pmuRead(uint8_t reg);
static int batteryPercent(){int v=pmuRead(0xA4);return v<0?-1:(v&0x7f);} // AXP2101 fuel gauge
static bool inNight(){if(!nightSleep||!ui.clockValid)return false;time_t now=time(nullptr);tm t{};localtime_r(&now,&t);return t.tm_hour>=23||t.tm_hour<6||(t.tm_hour==6&&t.tm_min<30);}
static void armWakeButtons(){ // rocker up/down/press and BOOT, all active-low
 for(int pin:{0,4,5,6}){rtc_gpio_init((gpio_num_t)pin);rtc_gpio_set_direction((gpio_num_t)pin,RTC_GPIO_MODE_INPUT_ONLY);rtc_gpio_pullup_en((gpio_num_t)pin);rtc_gpio_pulldown_dis((gpio_num_t)pin);}
 esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH,ESP_PD_OPTION_ON);
 esp_sleep_enable_ext1_wakeup((1ULL<<0)|(1ULL<<4)|(1ULL<<5)|(1ULL<<6),ESP_EXT1_WAKEUP_ANY_LOW);
}
// Seconds until the next 6:30 local; used as the timer wake for the nightly sleep.
static int64_t secondsUntilWake(){
 time_t now=time(nullptr);tm t{};localtime_r(&now,&t);t.tm_hour=6;t.tm_min=30;t.tm_sec=0;t.tm_isdst=-1;time_t wake=mktime(&t);
 if(wake<=now){t.tm_mday+=1;t.tm_isdst=-1;wake=mktime(&t);}return wake-now;
}
// Dark mode is a whole-frame inversion applied after rendering, so every page,
// logo and highlight flips together and the panel's partial updates stay consistent.
static void applyTheme(uint8_t* frame){if(darkMode)for(int i=0;i<48000;i++)frame[i]=~frame[i];}
static bool connectionPending=false,connectionFailed=false,finishSetup=false,scanning=false,wifiFromLauncher=false;static volatile bool apPollNow=false; // a phone just attached: count it at once
struct NetInfo {String ssid;int rssi,channel;bool open;};static std::vector<NetInfo> nets; // what the last scan found, for the setup page
static uint32_t connectionStarted=0,beginAt=0,finishAt=0;
static std::atomic<int> disconnectReason(0);
static std::atomic<bool> timeSynced(false);
static bool sntpStarted=false;
static String ssid,password,tz;
static const char* zones[]={"EST5EDT,M3.2.0,M11.1.0","CST6CDT,M3.2.0,M11.1.0","MST7MDT,M3.2.0,M11.1.0","PST8PDT,M3.2.0,M11.1.0","UTC0"};
static const char* zoneLabels[]={"Eastern","Central","Mountain","Pacific","UTC"};
struct FetchRequest {int league;char date[9];bool feed;char team[12];char game[16];char away[12],home[12];bool standings;char scope[8];bool weather,update,devotional,devoSync;uint8_t book,chapter,verse;char key[96];};
struct FetchResult {Snapshot snapshot;GameDetail detail;VoiceReply voice;Standings standings;Weather weather;int league;std::string date,team,game;bool feed=false,ok=false,stored=false,more=false,isDetail=false,isVoice=false,voiceInterim=false,isStandings=false,isWeather=false,isUpdate=false,installed=false,isDevotional=false,isDevoSync=false;std::string note;Devotional devotional;int fetched=0,code=0;};
struct VoiceJob {uint8_t* pcm;size_t len;char favorites[400];char key[96];bool speak,warm;char say[1100];char weather[700];char voice[12];uint8_t votdBook,votdChapter,votdVerse;uint8_t readBook,readChapter,readFrom,readTo;uint8_t cry;bool dex;}; // dex: the Pokedex is on, so voice may open it; cry: a Pokemon number whose cry plays first; read*: a passage to read verse by verse
struct Key {int button;ButtonEvent event;};
SET_LOOP_TASK_STACK_SIZE(16*1024); // VoiceJob copies and the renderer need more than the 8 KB default
static std::string readFileText(const std::string& path);static int dayOfYear();static std::string bibleChapterText(int book,int chapter);static void saveBiblePos(); // Bible helpers, defined with the reader below

// Vendor ESP-IDF driver powers the panel through PMU ALDO3 at 3.3 V.
// Preserve every unrelated regulator and all battery charging settings.
static int pmuRead(uint8_t reg){
 Wire.beginTransmission(0x34);Wire.write(reg);if(Wire.endTransmission()!=0)return -1;
 if(Wire.requestFrom(0x34,1)!=1)return -1;return Wire.read();
}
static bool pmuWrite(uint8_t reg,uint8_t value){Wire.beginTransmission(0x34);Wire.write(reg);Wire.write(value);return Wire.endTransmission()==0;}
// PMU LDO enable bits in register 0x90: ALDO1 (unused pull-up rail), ALDO2 (codec analog + microphone), ALDO3 (panel).
static bool pmuRail(uint8_t bit,bool on){int e=pmuRead(0x90);if(e<0)return false;return pmuWrite(0x90,on?(e|bit):(e&~bit));}
static const int EPD_PINS[]={EPD_SCK_PIN,EPD_MOSI_PIN,EPD_CS_PIN,EPD_RST_PIN,EPD_DC_PIN};
// Everything the ESP32 can switch off before deep sleep: codec standby and its
// analog rail, the amplifier, and the panel lines driven low and held so an
// unpowered panel is not back-fed through its protection diodes.
static void powerDownForSleep(){
 audio::sleep();pmuRail(0x02,false);pmuRail(0x01,false);
 for(int pin:EPD_PINS){pinMode(pin,OUTPUT);digitalWrite(pin,LOW);gpio_hold_en((gpio_num_t)pin);}
 pinMode(EPD_BUSY_PIN,INPUT);gpio_deep_sleep_hold_en();
 Serial.printf("SLEEP rails=%02x\n",pmuRead(0x90));
}
// After a wake: release the held pins and bring the codec rail back before the drivers initialize.
static void powerUpFromSleep(){
 gpio_deep_sleep_hold_dis();for(int pin:EPD_PINS)gpio_hold_dis((gpio_num_t)pin);
 // Only DCDC1 (3.3 V), ALDO2 (codec analog) and ALDO3 (panel) are wired on this board; the PMU
 // powers up with every converter enabled, so switch the unconnected ones off for good.
 pmuWrite(0x80,0x01);pmuWrite(0x90,0x06);pmuWrite(0x91,0x00);delay(10);
 {int en=pmuRead(0x41);if(en>=0)pmuWrite(0x41,en|0x0C);pmuWrite(0x49,0xFF);} // the PWR key reaches the PMU, not a GPIO: enable its short/long press flags (IRQ status 2, bits 3/2) and clear stale ones
 Serial.printf("PMU rails dcdc=%02x ldo=%02x/%02x\n",pmuRead(0x80),pmuRead(0x90),pmuRead(0x91));
}
static bool panelPower(bool on){
 int enables=pmuRead(0x90),voltage=pmuRead(0x94);if(enables<0||voltage<0){Serial.println("PANEL POWER: PMU unavailable");return false;}
 bool ok=(!on||pmuWrite(0x94,(voltage&0xe0)|28))&&pmuWrite(0x90,on?(enables|4):(enables&~4));
 Serial.printf("PANEL POWER on=%d ok=%d enable=%02x voltage=%02x\n",on,ok,pmuRead(0x90),pmuRead(0x94));delay(20);return ok;
}
static uint8_t bcd(int n){return ((n/10)<<4)|(n%10);}
static int dec(uint8_t n){return (n>>4)*10+(n&15);}
static bool readRtc(){
 Wire.beginTransmission(0x51);Wire.write(4);if(Wire.endTransmission()!=0)return false;
 if(Wire.requestFrom(0x51,7)!=7)return false;
 uint8_t r[7];for(auto& v:r)v=Wire.read();if(r[0]&0x80)return false;
 // Marker ensures the RTC was set in UTC by this app, not by factory firmware.
 if(!prefs.getBool("rtcUTC",false))return false;
 int y=2000+dec(r[6]),m=dec(r[5]&31),d=dec(r[3]&63);
 if(y<2025||m<1||m>12||d<1||d>31)return false;
 timeval t{(time_t)utcEpoch(y,m,d,dec(r[2]&63),dec(r[1]&127),dec(r[0]&127)),0};settimeofday(&t,nullptr);return true;
}
static void writeRtc(){
 time_t now=time(nullptr);tm b{};gmtime_r(&now,&b);
 Wire.beginTransmission(0x51);Wire.write(0);Wire.write(0);if(Wire.endTransmission()!=0)return;
 Wire.beginTransmission(0x51);Wire.write(4);
 for(int v:{b.tm_sec,b.tm_min,b.tm_hour,b.tm_mday,b.tm_wday,b.tm_mon+1,b.tm_year-100})Wire.write(bcd(v));
 if(Wire.endTransmission()==0)prefs.putBool("rtcUTC",true);
}
// Day views cache per league/date, the recent-games feed one file per league,
// team pages one file per league/team.
static String cachePath(int league,const std::string& date,bool feed,const std::string& team){
 if(!team.empty())return "/t"+String(league)+"_"+String(team.c_str())+".json";
 return feed?"/f"+String(league)+".json":"/s"+String(league)+"_"+String(date.c_str())+".json";
}
static bool loadCache(int league,const std::string& date,bool feed,const std::string& team,Snapshot& s){
 if(!fsOK)return false;File f=LittleFS.open(cachePath(league,date,feed,team),"r");if(!f||f.size()>200000)return false;
 JsonDocument d;auto err=deserializeJson(d,f);f.close();Snapshot candidate;
 if(err||!decodeCache(d,candidate)||candidate.league!=league)return false;
 if(!team.empty()){if(candidate.team!=team)return false;}
 else if(feed?candidate.span<=0:candidate.date!=date)return false;
 s=std::move(candidate);return true;
}
// Standings cache: one file per league, refreshed when older than six hours.
static String standingsPath(int league,const std::string& scope){return "/g"+String(league)+(scope.empty()?String(""):"_"+String(scope.c_str()))+".json";}
static bool loadStandings(int league,const std::string& scope,Standings& out){
 if(!fsOK)return false;File f=LittleFS.open(standingsPath(league,scope),"r");if(!f||f.size()>200000)return false;
 JsonDocument d;auto err=deserializeJson(d,f);f.close();Standings s;if(err||!decodeStandingsCache(d,s)||s.league!=league||s.scope!=scope)return false;out=std::move(s);return true;
}
// Room on the data partition for a cache of about `bytes`, keeping a margin: a full LittleFS
// searches every block for space and can stall the network task past the watchdog. A cache is
// only a cache: when there is no room it is not written.
static bool fsRoomFor(size_t bytes){
 const size_t total=LittleFS.totalBytes(),used=LittleFS.usedBytes(),free=total>used?total-used:0;
 if(free>=bytes+384*1024)return true;Serial.printf("FS low free=%u need=%u: cache not saved\n",(unsigned)free,(unsigned)bytes);return false;
}
static bool saveStandings(const Standings& s){
 if(!fsOK)return false;JsonDocument d;encodeStandings(s,d);if(!fsRoomFor(measureJson(d)))return false;File f=LittleFS.open(standingsPath(s.league,s.scope),"w");if(!f)return false;serializeJson(d,f);f.close();return true;
}
static void pruneCaches(){
 File root=LittleFS.open("/");std::vector<std::string> days,teams;
 for(File f=root.openNextFile();f;f=root.openNextFile()){String n=f.name();if(!n.endsWith(".json"))continue;if(n.startsWith("s"))days.emplace_back(n.c_str());else if(n.startsWith("t"))teams.emplace_back(n.c_str());}
 if(days.size()>56){std::sort(days.begin(),days.end(),[](auto&a,auto&b){return a.substr(3,8)<b.substr(3,8);});for(size_t i=0;i<days.size()-56;i++)LittleFS.remove(("/"+days[i]).c_str());}
 if(teams.size()>24){std::sort(teams.begin(),teams.end());for(size_t i=0;i<teams.size()-24;i++)LittleFS.remove(("/"+teams[i]).c_str());}
}
static bool saveCache(const Snapshot& s){
 if(!fsOK)return false;JsonDocument d;encodeCache(s,d);String path=cachePath(s.league,s.date,s.span>0,s.team),tmp=path+".tmp";
 if(!fsRoomFor(measureJson(d))){pruneCaches();return false;}
 File f=LittleFS.open(tmp,"w");if(!f)return false;size_t n=serializeJson(d,f);f.flush();f.close();
 if(n!=measureJson(d)){LittleFS.remove(tmp);return false;}
 if(!LittleFS.rename(tmp,path)){LittleFS.remove(tmp);return false;}pruneCaches();return true;
}
// Followed team ids per league, copied for the network task: college feeds keep their games even when unranked.
static std::mutex followedMutex;static std::vector<std::string> followedIds[LEAGUES];
static void syncFollowed(){std::lock_guard<std::mutex> lock(followedMutex);for(auto& v:followedIds)v.clear();for(const auto& f:ui.favorites)followedIds[f.league].push_back(f.id);}
static std::vector<std::string> followedIn(int league){std::lock_guard<std::mutex> lock(followedMutex);return followedIds[league];}
static void saveFavorites(){
 syncFollowed();JsonDocument d;auto a=d.to<JsonArray>();for(auto& f:ui.favorites){auto o=a.add<JsonObject>();o["league"]=f.league;o["id"]=f.id;o["name"]=f.name;}
 String s;serializeJson(d,s);prefs.putString("favorites",s);
}
static void loadFavorites(){
 JsonDocument d;if(deserializeJson(d,prefs.getString("favorites","[]")))return;
 for(JsonObject f:d.as<JsonArray>()){int l=f["league"]|-1;if(l>=0&&l<LEAGUES&&!js(f["id"]).empty()&&ui.favorites.size()<40)ui.favorites.push_back({l,js(f["id"]),clean(js(f["name"]))});}
 syncFollowed();
}
// Following by voice ("follow the Bears"): a team is followed once, in its league; both report what is true afterwards.
static bool followTeam(int league,const std::string& id,const std::string& name){
 for(const auto& f:ui.favorites)if(f.league==league&&f.id==id)return false;
 if(ui.favorites.size()>=40)return false;ui.favorites.push_back({league,id,clean(name)});saveFavorites();return true;
}
static bool unfollowTeam(int league,const std::string& id){
 for(auto i=ui.favorites.begin();i!=ui.favorites.end();++i)if(i->league==league&&i->id==id){ui.favorites.erase(i);saveFavorites();return true;}
 return false;
}
// The saved feeds of the leagues in season (the other half of the MLB / college basketball tab stays null).
static void loadFeeds(Snapshot feeds[LEAGUES],const Snapshot* fp[LEAGUES],const std::string& today,int64_t now){
 for(int l=0;l<LEAGUES;l++)fp[l]=inSeason(l,now)&&loadCache(l,today,true,"",feeds[l])?&feeds[l]:nullptr;
}
// One ESPN request decoded into a snapshot. Games are kept for [start, date]
// (start empty = exactly `date`) since some leagues return a week, or all of
// them for a team schedule.
static bool fetchBody(const String& url,ScoreBody& body,int& code){
 if(WiFi.status()!=WL_CONNECTED||time(nullptr)<=1700000000)return false;
 NetworkClientSecure client;client.setCACert(SCORE_ROOTS);client.setHandshakeTimeout(10);
 HTTPClient http;http.useHTTP10(true);http.setTimeout(10000);http.setConnectTimeout(8000);
 bool ok=false;const uint32_t t0=millis();
 if(http.begin(client,url)){
  http.addHeader("Accept-Encoding","identity");
  code=http.GET();
  if(code==200){int received=http.writeToStream(&body);ok=received>=0&&!body.failed;if(!ok)Serial.printf("SCORE transport error=%d limited=%d\n",received,body.failed);}
  else{char err[96]={0};client.lastError(err,sizeof(err)); // the TLS handshake needs ~40 KB of contiguous internal RAM; when it is short, GET returns -1
   Serial.printf("FETCH FAIL http=%d err=\"%s\" tls=\"%s\" %lums heap=%u largest=%u rssi=%d wifi=%d\n",code,HTTPClient::errorToString(code).c_str(),err,(unsigned long)(millis()-t0),ESP.getFreeHeap(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),WiFi.RSSI(),WiFi.status());}
  http.end();
 }else Serial.printf("FETCH FAIL begin url=%s heap=%u\n",url.c_str(),ESP.getFreeHeap());
 return ok;
}
static bool fetchJson(const String& url,const char* what,int league,const std::string& date,const std::string& start,bool allDates,Snapshot& out,int& code,bool rankedOnly=false,const std::vector<std::string>* keep=nullptr){
 ScoreBody body;if(!fetchBody(url,body,code))return false;
 ScoreJsonAllocator allocator;JsonDocument document(&allocator),filter;makeScoreFilter(filter);
 auto error=deserializeJson(document,(const char*)body.data,body.length,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30));
 bool ok=!error&&decodeScores(document,league,date,time(nullptr),out,start,allDates,rankedOnly,keep);
 Serial.printf("SCORE %s error=%s events=%u kept=%u valid=%d bytes=%u heap=%u\n",what,error.c_str(),(unsigned)document["events"].size(),(unsigned)out.games.size(),ok,(unsigned)body.length,ESP.getFreeHeap());
 return ok;
}
// Matchup detail: the scoreboard for the game's day, keeping one event's extras.
// Football uses the game summary (leaders per team, team totals); other
// leagues take the extras from that day's scoreboard.
// College basketball's default scoreboard carries only Top-25 games; another game is on its
// teams' conference boards (followed teams first), and all of Division I (groups=50, megabytes
// on a busy day) is the last resort.
static std::vector<int> followedConferences(int league,bool& unknown){
 std::vector<int> out;unknown=false;
 for(const auto& id:followedIn(league)){const int c=teamConference(league,id);if(!c)unknown=true;else if(std::find(out.begin(),out.end(),c)==out.end())out.push_back(c);}
 return out;
}
static bool fetchDetailFrom(int league,const std::string& date,const std::string& game,GameDetail& out,int& code,int group){
 const bool football=isFootball(league);
 String url="https://site.api.espn.com/apis/site/v2/sports/";url+=leagues[league].path;
 if(football){url+="/summary?event=";url+=game.c_str();}else{url+="/scoreboard?dates=";url+=date.c_str();url+="&limit=200";if(group)url+="&groups="+String(group);}
 ScoreBody body;if(!fetchBody(url,body,code))return false;
 ScoreJsonAllocator allocator;JsonDocument document(&allocator),filter;if(football)makeSummaryFilter(filter);else makeDetailFilter(filter);
 auto error=deserializeJson(document,(const char*)body.data,body.length,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30));
 bool ok=!error&&(football?decodeSummary(document,game,league,out):decodeDetail(document,game,league,out));
 Serial.printf("DETAIL game=%s group=%d error=%s ok=%d stats=%u line=%u bytes=%u heap=%u\n",game.c_str(),group,error.c_str(),ok,(unsigned)out.stats.size(),(unsigned)out.awayLine.size(),(unsigned)body.length,ESP.getFreeHeap());
 return ok;
}
static bool fetchDetail(int league,const std::string& date,const std::string& game,const std::string& away,const std::string& home,GameDetail& out,int& code){
 const bool ok=fetchDetailFrom(league,date,game,out,code,0);
 if(ok||league!=4||code!=200)return ok; // not on the Top-25 board: try the teams' conferences
 std::vector<int> groups;for(const auto& id:{away,home}){const int c=teamConference(league,id);if(c&&std::find(groups.begin(),groups.end(),c)==groups.end())groups.push_back(c);}
 for(int g:groups)if(fetchDetailFrom(league,date,game,out,code,g))return true;else if(code!=200)return false;
 return fetchDetailFrom(league,date,game,out,code,50);
}
// One day of a league's scoreboard. College feeds keep Top-25 games plus followed teams'
// games. Football asks for all of FBS (groups=80, about 60 games on a Saturday). Basketball
// takes its default board (the Top 25) plus one conference board per followed team's
// conference (15-130 KB, including members' non-conference games) rather than all of
// Division I (groups=50, up to 2.6 MB), which stays only for a followed team with no known conference.
static bool fetchDay(int league,const std::string& day,const std::string& date,const std::string& start,Snapshot& out,int& code){
 const std::vector<std::string> keep=isCollege(league)?followedIn(league):std::vector<std::string>{};
 String url="https://site.api.espn.com/apis/site/v2/sports/";url+=leagues[league].path;url+="/scoreboard?dates=";url+=day.c_str();url+="&limit=200";
 bool unknown=false;const std::vector<int> groups=league==4?followedConferences(league,unknown):std::vector<int>{};
 if(league==3)url+="&groups=80";else if(league==4&&unknown)url+="&groups=50";
 if(!fetchJson(url,("day="+day).c_str(),league,date,start,false,out,code,isCollege(league),&keep))return false;
 if(league!=4||unknown)return true;
 for(int g:groups){ // a partial day is a failed day: the caller retries rather than saving it
  Snapshot part;if(!fetchJson(url+"&groups="+String(g),("day="+day+" group="+std::to_string(g)).c_str(),league,date,start,false,part,code,true,&keep))return false;
  addGames(out,part);
 }
 return true;
}
// The schedule ahead: football by week number (this week and next), daily sports by tomorrow's date.
static bool fetchUpcoming(int league,const std::string& today,Snapshot& feed,int& code){
 Snapshot all;all.league=league;bool any=false;
 if(isFootball(league)){
  const std::vector<std::string> keep=followedIn(league);
  int week=currentWeek(feed);if(!week)return false;tm lt{};time_t t=time(nullptr);localtime_r(&t,&lt);const int year=lt.tm_year+1900-(lt.tm_mon<2?1:0);
  bool open=false;for(const auto& g:feed.games)if(g.seasonType==2&&g.week>0&&g.state!="post")open=true;
  if(!open&&week>1)week--; // every saved game is played: the week may still have games the feed has not seen, so start there
  for(int w=week;w<=week+1&&w<=18+(league==3?-2:0);w++){
   String url="https://site.api.espn.com/apis/site/v2/sports/";url+=leagues[league].path;url+="/scoreboard?dates="+String(year)+"&seasontype=2&week="+String(w)+"&limit=200";if(league==3)url+="&groups=80";
   Snapshot part;if(!fetchJson(url,("week="+std::to_string(w)).c_str(),league,today,"",true,part,code,league==3,&keep))continue;
   for(const auto& g:part.games)all.games.push_back(g);any=true;}
 }else{
  const std::string tomorrow=shiftDate(today,1);Snapshot part;
  if(fetchDay(league,tomorrow,tomorrow,tomorrow,part,code)){for(const auto& g:part.games)all.games.push_back(g);any=true;}
 }
 if(any)mergeUpcoming(feed,all,today,aheadDays[league],time(nullptr));
 return any;
}
// Team page: the season schedule (results carry scores) plus the team's games
// from the league feed, which covers leagues whose schedule feed omits results.
static bool fetchTeam(int league,const std::string& team,const std::string& date,Snapshot& out,int& code){
 String url="https://site.api.espn.com/apis/site/v2/sports/";url+=leagues[league].path;url+="/teams/";url+=team.c_str();url+="/schedule";
 if(!fetchJson(url,("team="+team).c_str(),league,date,"",true,out,code))return false;
 Snapshot feed;if(loadCache(league,date,true,"",feed))for(const auto& g:feed.games){
  if(!matches(g,team))continue;bool have=false;
  for(auto& h:out.games)if(h.id==g.id){have=true;if(h.away.conf.empty())h.away.conf=g.away.conf;if(h.home.conf.empty())h.home.conf=g.home.conf;} // the schedule feed lacks conference ids
  if(!have)out.games.push_back(g);
 }
 out.team=team;out.date=date;trimUpcoming(out);return true;
}
// The voice task keeps one TLS connection to OpenRouter across an interaction:
// opened while the user is still talking, reused for the speech request, then
// closed. Each handshake costs about a second on this chip.
static NetworkClientSecure* voiceClient=nullptr;
static HTTPClient* voiceHttp=nullptr; // long-lived: HTTPClient's destructor would close the socket
// Two TLS sessions do not fit in internal RAM: while the voice one is open, fetches wait their turn instead of failing.
// A connection only warmed up (and closed by the server later) stops counting after 30 seconds.
static std::atomic<bool> voiceHeld(false);static std::atomic<uint32_t> voiceHeldAt(0);
static bool voiceConnect(){
 voiceHeldAt=millis();voiceHeld=true;
 if(!voiceClient){voiceClient=new NetworkClientSecure;voiceClient->setCACert(SCORE_ROOTS);voiceClient->setHandshakeTimeout(20);voiceClient->setTimeout(20);}
 if(!voiceHttp)voiceHttp=new HTTPClient;
 if(voiceClient->connected())return true;
 uint32_t t=millis();bool ok=voiceClient->connect("openrouter.ai",443);Serial.printf("VOICE connect ok=%d %lums\n",ok,(unsigned long)(millis()-t));return ok;
}
static void voiceDisconnect(){if(voiceClient)voiceClient->stop();voiceHeld=false;}
static void voiceHeaders(HTTPClient& http,const char* key){
 http.setReuse(true);http.setTimeout(45000);http.setConnectTimeout(12000);
 http.addHeader("Content-Type","application/json");http.addHeader("Authorization",String("Bearer ")+key);
 http.addHeader("HTTP-Referer","https://pockle.local");http.addHeader("X-Title","Pockle");
}
// One OpenRouter request: WAV audio plus the saved scores as context, JSON back.
static VoiceReply askVoice(const VoiceJob& job){
 VoiceReply r;
 if(WiFi.status()!=WL_CONNECTED){r.error="VOICE NEEDS INTERNET";return r;}
 if(!job.key[0]){r.error="ADD A VOICE KEY IN WI-FI SETUP";return r;}
 Snapshot feeds[LEAGUES];const Snapshot* fp[LEAGUES];const std::string today=localDate(time(nullptr));
 loadFeeds(feeds,fp,today,time(nullptr));
 std::vector<Favorite> favs;{std::string all=job.favorites;size_t p=0;while(p<all.size()){size_t q=all.find('\n',p);std::string item=all.substr(p,q==std::string::npos?std::string::npos:q-p);size_t bar=item.find('|');if(bar!=std::string::npos)favs.push_back({atoi(item.substr(0,bar).c_str()),"",item.substr(bar+1)});if(q==std::string::npos)break;p=q+1;}}
 const std::string ctx=voiceContext(fp,favs,time(nullptr),job.weather);
 const std::string head="{\"response_format\":{\"type\":\"json_object\"},\"max_tokens\":1000,\"temperature\":0.2,\"messages\":[{\"role\":\"system\",\"content\":\""+jsonEscape(voiceSystemPrompt(job.dex))+"\"},{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\""+jsonEscape(ctx+"\nThe spoken request is attached as audio.")+"\"},{\"type\":\"input_audio\",\"input_audio\":{\"format\":\"wav\",\"data\":\"";
 const std::string tail="\"}}]}],"+voiceModelFields()+"}",tailBackup="\"}}]}],"+voiceModelFields(true)+"}"; // the models come last, so a second try only rewrites the end
 const size_t wavLen=44+job.len,b64Max=4*((wavLen+2)/3)+4;
 uint8_t* wav=(uint8_t*)heap_caps_malloc(wavLen,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 uint8_t* body=(uint8_t*)heap_caps_malloc(head.size()+b64Max+std::max(tail.size(),tailBackup.size()),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(!wav||!body){heap_caps_free(wav);heap_caps_free(body);r.error="OUT OF MEMORY";return r;}
 audio::wavHeader(wav,job.len);memcpy(wav+44,job.pcm,job.len);
 size_t olen=0;memcpy(body,head.data(),head.size());
 mbedtls_base64_encode(body+head.size(),b64Max,&olen,wav,wavLen);
 memcpy(body+head.size()+olen,tail.data(),tail.size());size_t bodyLen=head.size()+olen+tail.size();
 heap_caps_free(wav);
 int code=0;ScoreBody resp;uint32_t tConnect=0,tPost=0,tBody=0;
 // A cold TLS handshake or DNS miss can fail once: try again. A refusal goes once to the backup models.
 bool backup=false;
 for(int attempt=0;attempt<3;attempt++){
  if(attempt){
   if(code<=0){if(attempt>1&&!backup)break;delay(1500);}
   else if(voiceTryBackup(code)&&!backup){backup=true;memcpy(body+head.size()+olen,tailBackup.data(),tailBackup.size());bodyLen=head.size()+olen+tailBackup.size();Serial.printf("VOICE http=%d, asking the backup model\n",code);}
   else break;
   voiceDisconnect();resp.length=0;resp.failed=false;}
  uint32_t t0=millis();voiceConnect();tConnect=millis()-t0;
  HTTPClient& http=*voiceHttp;
  if(http.begin(*voiceClient,"https://openrouter.ai/api/v1/chat/completions")){
   voiceHeaders(http,job.key);
   uint32_t t1=millis();code=http.POST(body,bodyLen);tPost=millis()-t1;
   uint32_t t2=millis();if(code>0)http.writeToStream(&resp);else Serial.printf("VOICE attempt %d failed: %d\n",attempt+1,code);tBody=millis()-t2;
   http.end();
  }
 }
 Serial.printf("VOICE timing connect=%lums post=%lums body=%lums\n",(unsigned long)tConnect,(unsigned long)tPost,(unsigned long)tBody);
 heap_caps_free(body);
 if(resp.length&&!resp.failed){JsonDocument doc;if(!deserializeJson(doc,(const char*)resp.data,resp.length))r=parseVoiceReply(doc,fp);}
 if(r.ok&&(r.action==VoiceAction::Follow||r.action==VoiceAction::Unfollow)){ // say what will actually happen: the job carries the favorites by league and name
  bool have=false;for(const auto& f:favs)if(f.league==r.league&&f.name==clean(r.teamName))have=true;
  if(r.action==VoiceAction::Follow&&have)r.answer="The "+r.teamName+" are already in your favorites.";
  if(r.action==VoiceAction::Unfollow)r.answer=have?"Removing the "+r.teamName+" from your favorites.":"The "+r.teamName+" aren't in your favorites.";}
 if(!r.ok&&r.error.empty())r.error=code==200?"COULDN'T UNDERSTAND THAT":code==401?"VOICE KEY WAS REJECTED":code>0?"VOICE SERVICE ERROR "+std::to_string(code):"COULD NOT REACH THE VOICE SERVICE";
 Serial.printf("VOICE http=%d sent=%u got=%u ok=%d heard=\"%s\" answer=\"%s\" nav=%d/%s err=%s heap=%u\n",code,(unsigned)bodyLen,(unsigned)resp.length,r.ok,r.heard.c_str(),r.answer.c_str(),r.league,r.teamAbbr.c_str(),r.error.c_str(),ESP.getFreeHeap());
 return r;
}
static bool voiceHolding();
// Reads the answer aloud: the speech streams from OpenRouter as raw PCM
// (de-chunked here since HTTP/1.1 keeps the connection reusable) and is
// played as it arrives.
struct ChunkedReader {
 NetworkClient& c;bool chunked;long remaining;bool done=false;uint32_t last=millis();
 int read(uint8_t* out,size_t cap){
  if(done)return 0;
  if(chunked&&remaining<=0){
   String line=c.readStringUntil('\n');line.trim();if(line.isEmpty()){line=c.readStringUntil('\n');line.trim();}
   remaining=strtol(line.c_str(),nullptr,16);if(remaining<=0){done=true;return 0;}
  }
  if(!c.available()){if(!c.connected()||millis()-last>20000){done=true;return 0;}delay(2);return -1;}
  size_t want=chunked?std::min(cap,(size_t)remaining):cap;int n=c.read(out,want);
  if(n>0){last=millis();if(chunked)remaining-=n;if(!chunked&&remaining>0&&(remaining-=n)<=0)done=true;}
  return n;
 }
};
static std::atomic<int> speakState(0); // 0 idle, 1 fetching, 2 playing; the loop mirrors it into ui.speaking
static std::atomic<bool> speakAbort(false);
static bool voiceHolding(){return voiceHeld&&(speakState||millis()-voiceHeldAt<30000);}
// Stops a reading in progress: the stream loop bails out and the speaker drops what is queued.
static void stopSpeaking(){if(speakState){speakAbort=true;audio::playAbort();Serial.println("SPEAK stopped");}}
// Streams the spoken form of a text from the voice service; every decoded PCM chunk goes to the sink.
// When the first speech model refuses or sends nothing, the second one reads it.
static int speakStream(const std::string& answer,const char* key,const char* voice,const std::function<void(const uint8_t*,size_t)>& sink){
 int code=0;
 for(int model=0;model<TTS_MODEL_COUNT;model++){
  const std::string body=ttsRequestBody(answer,voice,model);uint32_t tStart=millis(),tConnect=0,tPost=0,tFirst=0;size_t pcmTotal=0;const size_t most=ttsMaxBytes(answer);
  uint32_t t0=millis();voiceConnect();tConnect=millis()-t0;code=0;
  HTTPClient& http=*voiceHttp;
  if(http.begin(*voiceClient,"https://openrouter.ai/api/v1/audio/speech")){
   voiceHeaders(http,key);
   uint32_t t1=millis();code=http.POST((uint8_t*)body.data(),body.size());tPost=millis()-t1;
   if(code==200){
    NetworkClient* stream=http.getStreamPtr();const int size=http.getSize();
    ChunkedReader reader{*stream,size<0,size<0?0:(long)size};
    static uint8_t buf[2049];PcmAligner align; // one byte of room in front for a carried half sample
    while(!speakAbort&&pcmTotal<most){
     int n=reader.read(buf+1,sizeof(buf)-1);if(n==0)break;if(n<0)continue;
     if(!tFirst)tFirst=millis()-tStart;
     align.push(buf+1,n,[&](const uint8_t* pcm,size_t len){sink(pcm,len);pcmTotal+=len;});
    }
    if(!reader.done){http.end();voiceDisconnect();} // cut short: the rest of the audio must not be read as the next reply
   }
   http.end();
  }
  Serial.printf("SPEAK model=%s http=%d connect=%lums post=%lums firstAudio=%lums pcm=%u (%.1fs) total=%lums\n",TTS_MODELS[model],code,(unsigned long)tConnect,(unsigned long)tPost,(unsigned long)tFirst,(unsigned)pcmTotal,pcmTotal/(2.0*TTS_RATE),(unsigned long)(millis()-tStart));
  if(pcmTotal||speakAbort||code==401||code==402)break;
  voiceDisconnect();
 }
 return code;
}
// Speaks a short text as it streams in (answers, the devotional).
static void speakAnswer(const std::string& answer,const char* key,const char* voice){
 speakState=1;speakAbort=false;struct Done{~Done(){speakState=0;}} done;bool playing=false;
 speakStream(answer,key,voice,[&](const uint8_t* pcm,size_t n){if(!playing){playing=audio::playBegin(TTS_RATE);if(playing)speakState=2;}if(playing)audio::playWrite(pcm,n);});
 if(playing){if(speakAbort)audio::playAbort();audio::playEnd();}
}
// Fetches a text's audio whole into PSRAM (up to a few minutes of speech).
struct Pcm {uint8_t* data=nullptr;size_t len=0,cap=0;};
static bool speakFetch(const std::string& text,const char* key,const char* voice,Pcm& out){
 out.len=0;
 speakStream(text,key,voice,[&](const uint8_t* pcm,size_t n){
  if(out.len+n>out.cap){const size_t cap=std::max(out.cap*2,std::max(out.len+n,(size_t)256*1024));if(cap>6*1024*1024)return;
   uint8_t* d=(uint8_t*)heap_caps_realloc(out.data,cap,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!d)return;out.data=d;out.cap=cap;}
  memcpy(out.data+out.len,pcm,n);out.len+=n;});
 return out.len>0;
}
// Reads verses from..to aloud one at a time: each verse's audio is fetched whole while the one
// before it plays, so there is no gap, the screen can follow the verse being read, and a pause
// lands on a verse that a resume can pick up again.
static BibleRef pausedAt;static int pausedTo=0; // where a paused reading picks up
static std::atomic<int> readingVerse(0),readingTo(0);static std::atomic<uint32_t> readingAt(0); // the verse playing now, the last verse wanted, book<<16|chapter<<8
static void readPassage(int book,int chapter,int from,int to,const char* key,const char* voice){
 const auto verses=bibleVerses(bibleChapterText(book,chapter));if(verses.empty())return;
 from=std::max(1,from);to=std::min(to,(int)verses.size());if(from>to)return;
 speakState=1;speakAbort=false;readingAt=((uint32_t)book<<16)|((uint32_t)chapter<<8);readingTo=to;
 struct Done{~Done(){speakState=0;readingVerse=0;}} done;const uint32_t t0=millis();int last=0;
 Pcm cur,next;speakFetch(verses[from-1],key,voice,next);
 for(int v=from;v<=to&&!speakAbort;v++){
  std::swap(cur,next);next.len=0;
  if(cur.len){readingVerse=v;last=v;
   if(!audio::playBegin(TTS_RATE))break;speakState=2;audio::playWrite(cur.data,cur.len&~size_t(1));
   if(v<to&&!speakAbort)speakFetch(verses[v],key,voice,next); // the next verse arrives while this one plays
   if(speakAbort)audio::playAbort();audio::playEnd();}
  else if(v<to&&!speakAbort)speakFetch(verses[v],key,voice,next);
 }
 heap_caps_free(cur.data);heap_caps_free(next.data);
 Serial.printf("READ %s verses %d-%d reached=%d aborted=%d %lums\n",bibleRefLabel({book,chapter,0}).c_str(),from,to,last,(int)speakAbort,(unsigned long)(millis()-t0));
}
// Web-backed follow-up for a fact the model could not answer from memory.
static std::string lookupFact(const std::string& question,const char* key){
 int code=0;ScoreBody resp;uint32_t t=millis();HTTPClient& http=*voiceHttp;
 for(int attempt=0;attempt<2&&(!attempt||voiceTryBackup(code));attempt++){
 const std::string body=lookupRequestBody(question,stamp(time(nullptr)),attempt>0);
 if(attempt){voiceDisconnect();resp.length=0;resp.failed=false;}
 voiceConnect();
 if(http.begin(*voiceClient,"https://openrouter.ai/api/v1/chat/completions")){voiceHeaders(http,key);code=http.POST((uint8_t*)body.data(),body.size());if(code>0)http.writeToStream(&resp);http.end();}
 }
 std::string answer;
 if(code==200&&resp.length&&!resp.failed){JsonDocument doc;if(!deserializeJson(doc,(const char*)resp.data,resp.length))answer=parseLookupReply(doc);}
 Serial.printf("LOOKUP http=%d %lums answer=\"%s\"\n",code,(unsigned long)(millis()-t),answer.c_str());
 return answer;
}
// One part of Pokemon n (card, plate or cry) from /dex/dex.bin, into PSRAM; the caller frees it. Null when missing.
static uint8_t* readDexPart(int n,int part,size_t& len){
 len=0;File f=LittleFS.open("/dex/dex.bin","r");if(!f)return nullptr;
 uint8_t head[6];if(f.read(head,6)!=6){f.close();return nullptr;}const int count=head[4]|(head[5]<<8);std::vector<uint8_t> table(dexHeaderSize(count));memcpy(table.data(),head,6);
 uint32_t off=0,size=0;if(count<1||f.read(table.data()+6,table.size()-6)!=(int)(table.size()-6)||!dexSlot(table.data(),table.size(),f.size(),n,part,off,size)||!f.seek(off)){f.close();return nullptr;}
 uint8_t* out=(uint8_t*)heap_caps_malloc(size+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!out){f.close();return nullptr;}
 size_t got=0;while(got<size){int r=f.read(out+got,size-got);if(r<=0)break;got+=r;}f.close();
 if(got!=size){heap_caps_free(out);return nullptr;}out[size]=0;len=size;return out;
}
// A Pokemon's cry (8-bit mu-law, 12 kHz), decoded into PSRAM and played through.
static void playCry(int n){
 if(!audio::available())return;size_t len=0;uint8_t* law=readDexPart(n,DEX_CRY,len);if(!law)return;
 int16_t* pcm=(int16_t*)heap_caps_malloc(len*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
 if(pcm){for(size_t i=0;i<len;i++)pcm[i]=mulawSample(law[i]);speakState=2;speakAbort=false;
  if(audio::playBegin(12000)){audio::playWrite((const uint8_t*)pcm,len*2);if(speakAbort)audio::playAbort();audio::playEnd();}speakState=0;}
 Serial.printf("CRY %d bytes=%u\n",n,(unsigned)len);heap_caps_free(law);heap_caps_free(pcm);
}
static void voiceTask(void*){
 VoiceJob job;
 for(;;){if(xQueueReceive(voiceQueue,&job,portMAX_DELAY)!=pdTRUE)continue;
  if(job.warm){if(WiFi.status()==WL_CONNECTED)voiceConnect();continue;}
  if(job.readBook&&!job.pcm){readPassage(job.readBook,job.readChapter,job.readFrom,job.readTo,job.key,job.voice);voiceDisconnect();continue;} // a reading resumed from the page
  if(job.cry&&!job.pcm){playCry(job.cry);if(job.say[0]&&job.key[0]&&!speakAbort)speakAnswer(job.say,job.key,job.voice);voiceDisconnect();continue;} // a Pokemon's cry, then (asked by voice) its entry
  if(job.say[0]&&!job.pcm){speakAnswer(job.say,job.key,job.voice);voiceDisconnect();continue;} // read-aloud request (devotional, USB speech test)
  FetchResult* result=new FetchResult;result->isVoice=true;result->voice=askVoice(job);heap_caps_free(job.pcm);
  if(result->voice.ok&&(result->voice.action==VoiceAction::Fact||result->voice.action==VoiceAction::Answer)&&result->voice.lookup){ // the model flagged a present-day question: ask the web
   FetchResult* interim=new FetchResult;interim->isVoice=true;interim->voiceInterim=true;xQueueSend(resultQueue,&interim,portMAX_DELAY);
   std::string found=lookupFact(result->voice.heard,job.key);if(!found.empty())result->voice.answer=found;
  }
  bool speak=job.speak&&result->voice.ok&&(result->voice.action==VoiceAction::Answer||result->voice.action==VoiceAction::Fact||result->voice.action==VoiceAction::Follow||result->voice.action==VoiceAction::Unfollow||(result->voice.action==VoiceAction::OpenWeather&&!result->voice.answer.empty()));std::string answer=result->voice.answer;
  if(result->voice.ok&&result->voice.action==VoiceAction::OpenDevotional&&result->voice.read&&job.say[0]){answer=job.say;speak=job.speak;} // the devotional text rides along in the job
  BibleRef readRef; // "read me John 3:16" or "read Psalm 23": the words come from the chapter file, not the model, one verse at a time
  if(result->voice.ok&&result->voice.action==VoiceAction::OpenBible&&result->voice.read){
   BibleRef daily;daily.book=job.votdBook;daily.chapter=job.votdChapter;daily.verse=job.votdVerse; // the day's verse as the launcher shows it (a devotional file may have set it)
   const BibleRef r=result->voice.daily?(daily.valid()?daily:verseOfDay(dayOfYear())):result->voice.bible;
   if(r.valid()&&job.speak){readRef=r;speak=false;}
  }
  xQueueSend(resultQueue,&result,portMAX_DELAY); // the screen shows the answer while the speech is fetched
  if(readRef.valid())readPassage(readRef.book,readRef.chapter,readRef.verse>0?readRef.verse:1,readRef.verse>0?readRef.verse:255,job.key,job.voice);
  else if(speak)speakAnswer(answer,job.key,job.voice);
  voiceDisconnect();
 }
}
static bool fetchStandings(int league,const std::string& scope,Standings& out,int& code){
 String url="https://site.api.espn.com/apis/v2/sports/";url+=leagues[league].path;url+="/standings?";if(isCollege(league))url+="group="+String(scope.c_str());else url+="level=3";
 ScoreBody body;uint32_t t=millis();if(!fetchBody(url,body,code))return false;
 ScoreJsonAllocator allocator;JsonDocument document(&allocator),filter;makeStandingsFilter(filter);
 auto error=deserializeJson(document,(const char*)body.data,body.length,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30));
 bool ok=!error&&decodeStandings(document,league,time(nullptr),out,scope);
 Serial.printf("STANDINGS league=%d error=%s ok=%d groups=%u bytes=%u %lums heap=%u\n",league,error.c_str(),ok,(unsigned)out.groups.size(),(unsigned)body.length,(unsigned long)(millis()-t),ESP.getFreeHeap());
 return ok;
}
// Weather: the location comes once from the public IP and stays in NVS; the forecast is one small request.
static bool fetchWeather(Weather& out,int& code){
 String lat=prefs.getString("lat",""),lon=prefs.getString("lon",""),city=prefs.getString("city",""),query=prefs.getString("locq","");
 if(lat.isEmpty()||lon.isEmpty()){ // a typed ZIP or city wins; otherwise the public IP's rough location
  const bool typed=!query.isEmpty();
  ScoreBody body;if(!fetchBody(typed?geocodeUrl(query.c_str()).c_str():"https://ipinfo.io/json",body,code)){Serial.printf("WEATHER location http=%d\n",code);return false;}
  JsonDocument d;if(deserializeJson(d,(const char*)body.data,body.length))return false;std::string la,lo,ci;
  if(!(typed?decodeGeocode(d,la,lo,ci):decodeLocation(d,la,lo,ci))){Serial.printf("WEATHER location not found for %s\n",typed?query.c_str():"ip");return false;}
  lat=la.c_str();lon=lo.c_str();city=ci.c_str();prefs.putString("lat",lat);prefs.putString("lon",lon);prefs.putString("city",city);Serial.printf("WEATHER location saved city=%s from %s\n",city.c_str(),typed?"typed":"ip");
 }
 ScoreBody body;if(!fetchBody(weatherUrl(lat.c_str(),lon.c_str()).c_str(),body,code))return false;
 JsonDocument d;if(deserializeJson(d,(const char*)body.data,body.length))return false;
 out.city=city.c_str();return decodeWeather(d,time(nullptr),out);
}
// --- Over-the-air updates from the latest GitHub release (version.json, then RetroSports.bin into the inactive app slot).
static bool newerVersion(const std::string& a,const std::string& b){ // a > b, "1.5.0" style
 int x[3]={0,0,0},y[3]={0,0,0};sscanf(a.c_str(),"%d.%d.%d",&x[0],&x[1],&x[2]);sscanf(b.c_str(),"%d.%d.%d",&y[0],&y[1],&y[2]);
 for(int i=0;i<3;i++){if(x[i]!=y[i])return x[i]>y[i];}return false;
}
static bool fetchUpdate(std::string& note,bool& installed){
 installed=false;if(WiFi.status()!=WL_CONNECTED){note="NO WI-FI";return false;}
 NetworkClientSecure client;client.setCACert(SCORE_ROOTS);client.setHandshakeTimeout(15);
 HTTPClient http;http.setTimeout(20000);http.setConnectTimeout(10000);http.setReuse(false);
 const char* headers[]={"Location"};http.collectHeaders(headers,1);
 // GitHub answers with two redirects (latest -> tagged -> asset host); chase them by hand and log each hop.
 auto open=[&](const String& first)->int{String url=first;int code=0;
  for(int hop=0;hop<6;hop++){if(!http.begin(client,url))return -1;code=http.GET();Serial.printf("UPDATE hop %d http=%d %s\n",hop,code,url.substring(0,90).c_str());
   if(code==301||code==302||code==303||code==307||code==308){url=http.header("Location");http.end();if(url.isEmpty())return -2;continue;}
   return code;}
  return -3;};
 std::string version;
 int code=open(String(OTA_RELEASE_URL)+"version.json");
 if(code!=200){http.end();note="NO RELEASE FOUND ("+std::to_string(code)+")";return false;}
 {String body=http.getString();Serial.printf("UPDATE version.json: %s\n",body.substring(0,80).c_str());JsonDocument d;if(deserializeJson(d,body)){http.end();note="BAD VERSION FILE";return false;}version=d["version"].as<const char*>()?d["version"].as<const char*>():"";}
 http.end();
 Serial.printf("UPDATE latest=%s running=%s\n",version.c_str(),FIRMWARE_VERSION);
 if(version.empty()||!newerVersion(version,FIRMWARE_VERSION)){note="UP TO DATE";return true;}
 code=open(String(OTA_RELEASE_URL)+"RetroSports.bin");const int size=http.getSize();
 if(code!=200||size<=0){http.end();note="DOWNLOAD FAILED ("+std::to_string(code)+")";return false;}
 if(!Update.begin(size)){http.end();note="NO ROOM FOR UPDATE";return false;}
 const uint32_t t0=millis();const size_t written=Update.writeStream(http.getStream());http.end();
 if(written!=(size_t)size||!Update.end()||!Update.isFinished()){note="INSTALL FAILED: "+std::string(Update.errorString());Update.abort();Serial.printf("UPDATE failed written=%u/%d err=%s\n",(unsigned)written,size,Update.errorString());return false;}
 Serial.printf("UPDATE installed v%s (%d bytes, %lums)\n",version.c_str(),size,(unsigned long)(millis()-t0));
 note="INSTALLED V"+version+" - RESTARTING";installed=true;return true;
}
// --- Devotional library: every day's file from the repo mirrored on LittleFS, synced by content hash
// (one index request, then only the days that changed, at most 40 per pass).
static bool syncDevotionals(int& fetched,int& code){
 fetched=0;NetworkClientSecure client;client.setCACert(SCORE_ROOTS);client.setHandshakeTimeout(15);
 HTTPClient http;http.setReuse(true);http.setTimeout(15000);http.setConnectTimeout(10000);
 if(!http.begin(client,DEVOTIONAL_BASE_URL "index.json"))return false;
 code=http.GET();if(code!=200){http.end();Serial.printf("DEVOSYNC index http=%d\n",code);return false;}
 JsonDocument remote;const bool ok=!deserializeJson(remote,http.getString());http.end();if(!ok)return false;
 JsonDocument local;deserializeJson(local,readFileText("/devo/index.json"));LittleFS.mkdir("/devo");
 int total=0;
 for(JsonPairConst kv:remote.as<JsonObjectConst>()){const std::string day=kv.key().c_str();const char* h=kv.value().as<const char*>();if(!h||day.size()!=5)continue;total++;
  const char* lh=local[day].as<const char*>();const std::string path="/devo/"+day+".json";
  if(lh&&!strcmp(lh,h)&&LittleFS.exists(path.c_str()))continue;
  if(fetched>=40)break;
  if(!http.begin(client,String(DEVOTIONAL_BASE_URL)+day.c_str()+".json"))continue;
  const int c=http.GET();if(c==200){const String body=http.getString();File f=LittleFS.open(path.c_str(),"w");if(f){f.print(body);f.close();local[day]=h;fetched++;}}
  http.end();
 }
 std::string out;serializeJson(local,out);File f=LittleFS.open("/devo/index.json","w");if(f){f.print(out.c_str());f.close();}
 Serial.printf("DEVOSYNC fetched=%d of %d listed\n",fetched,total);return true;
}
// --- Today's devotional: the local file if the library has it, else one chat request with the verse and its neighbours.
static bool fetchDevotional(const FetchRequest& req,Devotional& out,int& code){
 BibleRef ref;ref.book=req.book;ref.chapter=req.chapter;ref.verse=req.verse;if(!ref.valid())return false;
 const auto verses=bibleVerses(bibleChapterText(ref.book,ref.chapter));if(ref.verse<1||ref.verse>(int)verses.size())return false;
 tm now{};time_t t=time(nullptr);localtime_r(&t,&now);
 { // the library's file for today comes first (no network needed); without one the model writes it (when there is a key)
  const std::string body=readFileText(devotionalLocalPath(now.tm_mon+1,now.tm_mday));
  if(!body.empty()){
   auto verseFor=[&](const BibleRef& r){const auto vs=bibleVerses(bibleChapterText(r.book,r.chapter));return r.verse>=1&&r.verse<=(int)vs.size()?vs[r.verse-1]:std::string();};
   if(decodeDevotionalFile(body,now.tm_yday,ref,verses[ref.verse-1],verseFor,out)){JsonDocument idx;deserializeJson(idx,readFileText("/devo/index.json"));const char* h=idx[devotionalDayKey(now.tm_mon+1,now.tm_mday)].as<const char*>();out.hash=h?h:"";
    Serial.printf("DEVOTIONAL file %02d-%02d: %s\n",now.tm_mon+1,now.tm_mday,out.title.c_str());return true;}
   Serial.println("DEVOTIONAL file did not parse");}
 }
 if(!req.key[0]||req.feed)return false; // feed=true here means "file only": the model already wrote today's
 std::string context;for(int v=std::max(1,ref.verse-6);v<=std::min((int)verses.size(),ref.verse+6)&&context.size()<1400;v++)context+=std::to_string(v)+" "+verses[v-1]+" ";
 NetworkClientSecure client;client.setCACert(SCORE_ROOTS);client.setHandshakeTimeout(15);
 HTTPClient http;http.setTimeout(45000);http.setConnectTimeout(10000);
 if(!http.begin(client,"https://openrouter.ai/api/v1/chat/completions"))return false;
 http.addHeader("Content-Type","application/json");http.addHeader("Authorization",String("Bearer ")+req.key);
 std::string body=devotionalRequestBody(ref,verses[ref.verse-1],context);code=http.POST((uint8_t*)body.data(),body.size());
 if(voiceTryBackup(code)){Serial.printf("DEVOTIONAL http=%d, asking the backup model\n",code);http.end();client.stop();
  if(!http.begin(client,"https://openrouter.ai/api/v1/chat/completions"))return false;
  http.addHeader("Content-Type","application/json");http.addHeader("Authorization",String("Bearer ")+req.key);
  body=devotionalRequestBody(ref,verses[ref.verse-1],context,true);code=http.POST((uint8_t*)body.data(),body.size());}
 if(code!=200){http.end();Serial.printf("DEVOTIONAL http=%d\n",code);return false;}
 const String reply=http.getString();http.end();JsonDocument d;const bool parsed=!deserializeJson(d,reply);
 const bool ok=parsed&&parseDevotional(d,ref,verses[ref.verse-1],now.tm_yday,out);
 if(!ok)Serial.printf("DEVOTIONAL unparsed: %s\n",reply.substring(0,160).c_str());
 return ok;
}
static void networkTask(void*){
 FetchRequest req;
 for(;;){if(xQueueReceive(requestQueue,&req,portMAX_DELAY)!=pdTRUE)continue;
  FetchResult* result=new FetchResult;result->league=req.league;result->date=req.date;result->feed=req.feed;result->team=req.team;result->game=req.game;
  if(req.devoSync){
   result->isDevoSync=true;result->ok=syncDevotionals(result->fetched,result->code);
  }else if(req.devotional){
   result->isDevotional=true;result->ok=fetchDevotional(req,result->devotional,result->code);
  }else if(req.update){
   result->isUpdate=true;result->ok=fetchUpdate(result->note,result->installed);
  }else if(req.weather){
   result->isWeather=true;result->ok=fetchWeather(result->weather,result->code);
  }else if(req.standings){
   result->isStandings=true;result->ok=fetchStandings(req.league,req.scope,result->standings,result->code);if(result->ok)result->stored=saveStandings(result->standings);
  }else if(req.game[0]){
   result->isDetail=true;result->ok=fetchDetail(req.league,req.date,req.game,req.away,req.home,result->detail,result->code);
  }else if(req.team[0]){
   result->ok=fetchTeam(req.league,req.team,req.date,result->snapshot,result->code);
  }else if(!req.feed){
   result->ok=fetchDay(req.league,req.date,req.date,"",result->snapshot,result->code);
  }else{
   // Recent-games feed: refresh today (and yesterday while it has games still
   // going), backfill a few uncovered days, and merge into the saved feed.
   const int span=feedDays[req.league];const std::string end=req.date,start=shiftDate(end,-span);
   Snapshot feed;loadCache(req.league,end,true,"",feed);feed.league=req.league;
   bool any=false,skipped=false;
   for(const auto& day:feedMissing(feed,start,end)){
    if(any&&voiceHolding())break; // the rest after the voice is done
    Snapshot part;if(!fetchDay(req.league,day,end,start,part,result->code)){
     skipped=true;if(result->code!=200||day==end)break; // no connection, or no scores for today: try again later
     continue;} // one day that does not read must not hide the days before it
    mergeFeed(feed,part,day,start,end,span);any=true;
   }
   // The schedule ahead rides along every six hours (schedules change, but not by the minute).
   const bool force=(upcomingForce>>req.league)&1;
   // After a wake the scores go to the screen first: the schedule (half a megabyte for the NFL) waits for the next round.
   static uint8_t scoresShown=0;const bool due=force||time(nullptr)-feed.upcomingAt>6*3600,wait=due&&any&&!((scoresShown>>req.league)&1);
   if(any)scoresShown|=1<<req.league;
   if(due&&!wait){if(fetchUpcoming(req.league,end,feed,result->code))any=true;}
   if(force&&!wait)upcomingForce&=~(1<<req.league);
   if(any){result->ok=true;result->more=wait||(!skipped&&feedHasGaps(feed,start,end));result->snapshot=std::move(feed);}
  }
  // Flash writes stay off the UI task so a save never delays a key press.
  if(result->ok&&!result->isDetail&&!result->isStandings)result->stored=saveCache(result->snapshot);
  xQueueSend(resultQueue,&result,portMAX_DELAY);
 }
}
static void inputTask(void*){
 const int pins[]={4,6,5,0};Button buttons[4];for(int p:pins)pinMode(p,INPUT_PULLUP);
 for(;;){uint32_t now=millis();for(int i=0;i<4;i++){auto event=buttons[i].update(digitalRead(pins[i])==LOW,now,i==2||i==3);/* holds: rocker = voice, BOOT = sleep */if(event!=ButtonEvent::None){Key k{i,event};xQueueSend(inputQueue,&k,0);}}vTaskDelay(pdMS_TO_TICKS(10));}
}
// Which pages fetch only their own league (the rest rotate through the leagues in the background).
static bool viewPage(){return ui.page==Page::Games||ui.page==Page::Detail||((ui.page==Page::Home||ui.page==Page::Launcher||ui.page==Page::Schedule)&&ui.tab>0);}
// A league wants a background fetch: never fetched since the wake, live and a minute old, or idle and fifteen minutes old (on a refresh wake, the planned ones).
static bool leagueWanted(int x,uint32_t now){if(!inSeason(x,time(nullptr)))return false;if(refreshWake)return ((refreshMaskBits>>x)&1)&&!leagueFetched[x];return leagueFetched[x]==0||(leagueLive[x]&&now-leagueFetched[x]>60000)||now-leagueFetched[x]>IDLE_POLL_MS;}
// The background's next league, or -1: live ones first, then any that is stale, then those with past days still to fill in.
static int nextLeague(uint32_t now){
 for(int pass=0;pass<3;pass++)for(int t=0;t<LEAGUES;t++){const int x=(backgroundLeague+t)%LEAGUES;
  if(pass==2?leagueMore[x]&&inSeason(x,time(nullptr)):leagueWanted(x,now)&&(pass==1||leagueLive[x]))return x;}
 return -1;
}
static bool sameView(int league,const std::string& date,bool feed,const std::string& team){
 return league==ui.league&&team==ui.filter&&(!team.empty()||(date==ui.date&&feed==ui.feed));
}
static void requestScores(int league,const std::string& date,bool feed,const std::string& team=""){
 if(requestBusy||!ui.online||!ui.clockValid||!validDate(date)||team.size()>=sizeof(FetchRequest::team))return;
 FetchRequest r{};r.league=league;r.feed=feed;snprintf(r.date,sizeof(r.date),"%s",date.c_str());snprintf(r.team,sizeof(r.team),"%s",team.c_str());
 // Only redraw for "updating" when there is nothing to show yet; otherwise the
 // page would flash twice a minute for a status line.
 if(xQueueSend(requestQueue,&r,0)==pdTRUE){requestBusy=true;if(sameView(league,date,feed,team)){ui.fetching=true;if(ui.snapshot.games.empty())dirty=true;}}
}
static uint32_t nextWeather=0;
// A new ZIP or city: forget the coordinates so the next weather fetch geocodes it.
static void setLocation(const String& query){prefs.putString("locq",query);prefs.remove("lat");prefs.remove("lon");prefs.remove("city");nextWeather=0;Serial.printf("WEATHER location set to \"%s\"\n",query.c_str());}
static bool updateBusy=false,autoUpdateCheck=false;static uint32_t restartAt=0;
static Page translationFrom=Page::Settings;static int translationFromSel=7; // where the version picker returns to
// Manual: show the update page while it runs. Automatic (6:30 wake): silent unless a newer build installs.
static void requestUpdate(bool manual){
 if(requestBusy||!ui.online||!ui.clockValid||updateBusy)return;FetchRequest r{};r.update=true;
 if(xQueueSend(requestQueue,&r,0)==pdTRUE){requestBusy=true;updateBusy=true;if(manual){ui.page=Page::Update;ui.updateNote="CHECKING FOR A NEW VERSION...";ui.selected=0;dirty=true;}}
}
static void requestWeather(){
 if(requestBusy||!ui.online||!ui.clockValid)return;FetchRequest r{};r.weather=true;
 if(xQueueSend(requestQueue,&r,0)==pdTRUE)requestBusy=true;
}
static void requestDetail(const Game& g){
 const std::string date=gameDate(g);
 if(requestBusy||!ui.online||!ui.clockValid||!validDate(date)||g.id.empty()||g.id.size()>=sizeof(FetchRequest::game))return;
 FetchRequest r{};r.league=ui.league;snprintf(r.date,sizeof(r.date),"%s",date.c_str());snprintf(r.game,sizeof(r.game),"%s",g.id.c_str());
 snprintf(r.away,sizeof(r.away),"%s",g.away.id.c_str());snprintf(r.home,sizeof(r.home),"%s",g.home.id.c_str());
 if(xQueueSend(requestQueue,&r,0)==pdTRUE)requestBusy=true;
}
static void requestStandings(int league,const std::string& scope){
 if(requestBusy||!ui.online||!ui.clockValid||(isCollege(league)&&scope.empty()))return;
 FetchRequest r{};r.league=league;r.standings=true;snprintf(r.date,sizeof(r.date),"%s",localDate(time(nullptr)).c_str());snprintf(r.scope,sizeof(r.scope),"%s",scope.c_str());
 if(xQueueSend(requestQueue,&r,0)==pdTRUE){requestBusy=true;ui.standingsLoading=true;}
}
// The college conference a team belongs to, from any saved game it played.
static std::string teamConference(const std::string& teamId){
 for(const auto& g:ui.snapshot.games){if(g.away.id==teamId&&!g.away.conf.empty())return g.away.conf;if(g.home.id==teamId&&!g.home.conf.empty())return g.home.conf;}
 return "";
}
// Make sure the standings for this league (and, for college, conference) are in memory; fetch when missing or stale.
static std::string standingsScopeWanted;static int standingsLeagueWanted=-1;
static void ensureStandings(int league,const std::string& scope){
 if(ui.standings.league!=league||ui.standings.scope!=scope){ui.standings=Standings{};loadStandings(league,scope,ui.standings);}
 standingsLeagueWanted=league;standingsScopeWanted=scope; // the loop keeps trying while the network task is busy
}
// Called from the loop: fetch the wanted standings when missing or older than six hours.
static void standingsUpkeep(){
 if(standingsLeagueWanted<0||ui.standingsLoading||requestBusy)return;
 const bool relevant=ui.page==Page::Standings||(ui.page==Page::Games&&!ui.filter.empty());if(!relevant){standingsLeagueWanted=-1;return;}
 if(isCollege(standingsLeagueWanted)&&ui.page==Page::Games){std::string c=teamConference(ui.filter);if(!c.empty())standingsScopeWanted=c;} // a college team's conference is known once its games load
 const bool stale=ui.standings.league!=standingsLeagueWanted||ui.standings.scope!=standingsScopeWanted||time(nullptr)-ui.standings.updated>6*3600;
 if(stale)requestStandings(standingsLeagueWanted,standingsScopeWanted);
}
// Resolve which groups the standings page shows: a team's division and conference, or a named group.
static void aimStandings(){
 ui.standingsGroup=ui.standingsAlt=-1;if(ui.standings.league!=ui.league)return;
 if(!ui.standingsWant.empty()){int g=findGroup(ui.standings,ui.standingsWant);if(g>=0){ui.standingsGroup=g;if(ui.standings.groups[g].parent>=0)ui.standingsAlt=ui.standings.groups[g].parent;}return;}
 int d,c;teamGroups(ui.standings,ui.filter,d,c);if(d>=0){ui.standingsGroup=d;ui.standingsAlt=c;}else if(c>=0)ui.standingsGroup=c;
}
static void openStandings(int league,const std::string& teamId,const std::string& want,const std::string& scope,bool conferenceFirst){
 ui.league=league;ui.filter=teamId;ui.standingsWant=want;ui.page=Page::Standings;ui.selected=0;
 ensureStandings(league,isCollege(league)?scope:"");aimStandings();
 if(conferenceFirst&&ui.standingsAlt>=0)std::swap(ui.standingsGroup,ui.standingsAlt);
 dirty=true;
}
static void loadView(){
 ui.snapshot=Snapshot{};ui.snapshot.league=ui.league;ui.snapshot.date=ui.date;ui.snapshot.span=ui.feed?feedDays[ui.league]:0;ui.snapshot.team=ui.filter;
 loadCache(ui.league,ui.date,ui.feed,ui.filter,ui.snapshot);ui.failed=false;ui.fetching=false;ui.selected=0;ui.listPage=0;nextFetch=0;dirty=true;
 if(!ui.snapshot.games.empty()&&(ui.feed||!ui.filter.empty()))ui.selected=1; // feeds and team pages start on the first game
}
// Home shows the newest games across all leagues from the cached feeds.
// Home data: the ALL tab groups recent games from every feed; a league tab
// loads that league's feed into the snapshot and shows it like the scoreboard.
// Latest games across the four saved feeds, packed into `avail` pixels.
static void loadRecent(int avail){
 const std::string today=ui.clockValid?localDate(time(nullptr)):ui.date;
 Snapshot feeds[LEAGUES];const Snapshot* fp[LEAGUES];loadFeeds(feeds,fp,today,time(nullptr));
 ui.recent=recentGamesGrouped(fp,avail,56,28,&ui.favorites); // followed teams only, once any are followed
}
// A league tab's feed into ui.snapshot (shared by the launcher and the sports home).
static void loadLeagueTab(){
 const std::string today=ui.clockValid?localDate(time(nullptr)):ui.date;
 ui.recent.clear();ui.league=tabLeague(ui.tab,time(nullptr));ui.filter.clear();ui.feed=true;ui.date=today;followToday=true;
 ui.snapshot=Snapshot{};ui.snapshot.league=ui.league;ui.snapshot.date=today;ui.snapshot.span=feedDays[ui.league];
 loadCache(ui.league,today,true,"",ui.snapshot);ui.failed=false;ui.fetching=false;
}
static void buildLauncher(){if(ui.tab==0)loadRecent(launcherBottom(ui)-launcherScoresTop(ui)-mineHint(ui));else loadLeagueTab();}
// Reads the saved feeds to plan the next refresh wake: how long to sleep and which leagues to fetch.
static int64_t planRefresh(int& mask){
 const std::string today=ui.clockValid?localDate(time(nullptr)):ui.date;const int64_t now=time(nullptr);
 Snapshot feeds[LEAGUES];const Snapshot* fp[LEAGUES];loadFeeds(feeds,fp,today,now);
 mask=refreshMask(fp,now);return refreshDelay(fp,now);
}
static void goLauncher(int sel=-1){ui.page=Page::Launcher;ui.selected=sel<0?LAUNCH_TAB0+ui.tab:sel;ui.filter.clear();ui.detailFromHome=false;buildLauncher();dirty=true;}
static void buildRecent(){
 const std::string today=ui.clockValid?localDate(time(nullptr)):ui.date;
 if(ui.tab==0){
  loadRecent(768-68-mineHint(ui));if(ui.selected>=HOME_ALL_ROW+(int)ui.recent.size())ui.selected=0;
 }else{
  loadLeagueTab();
  if(ui.selected>=HOME_ROW+(int)visibleGames(ui).size())ui.selected=ui.tab;
 }
}
// --- Bible: chapters come off LittleFS, the reading position lives in NVS.
static std::string readFileText(const std::string& path){
 File f=LittleFS.open(path.c_str(),"r");if(!f)return "";std::string s;s.reserve(f.size()+1);
 char buf[512];while(f.available()){int n=f.readBytes(buf,sizeof(buf));if(n<=0)break;s.append(buf,n);}f.close();return s;
}
static int dayOfYear(){tm lt{};time_t now=time(nullptr);localtime_r(&now,&lt);return lt.tm_yday;}
// The selected translation's book, decompressed into PSRAM with the ROM inflater and kept
// until another book is wanted (Psalms, the largest, is about 430 KB of text).
static String bibleCode="bsb";
// One inflated book stays cached. The main task (the reader) and the voice task (reading aloud)
// both come through here, so a mutex guards the cache, and a failed load returns nothing rather
// than the previous book or translation (which once left the screen showing one translation
// under another's name).
static std::mutex bibleCacheLock;
// zlib inflate with the decompressor's state (about 11 KB) in PSRAM: miniz's mem_to_mem keeps it on
// the stack, which overflowed the loop task when a Pokedex card opened from the list (deep key handling).
static size_t inflateTo(uint8_t* out,size_t outLen,const uint8_t* in,size_t inLen){
 tinfl_decompressor* d=(tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!d)return 0;
 tinfl_init(d);size_t inBytes=inLen,outBytes=outLen;
 const tinfl_status st=tinfl_decompress(d,in,&inBytes,out,out,&outBytes,TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
 heap_caps_free(d);return st==TINFL_STATUS_DONE?outBytes:0;
}
static std::string bibleBookText(int book){
 std::lock_guard<std::mutex> guard(bibleCacheLock);
 static int cachedBook=0;static std::string cachedCode;static std::string cached;
 const std::string code=bibleCode.c_str();
 if(book==cachedBook&&cachedCode==code)return cached;
 cached.clear();cachedBook=0;if(!fsOK)return cached;
 File f=LittleFS.open(bibleBookPath(code,book).c_str(),"r");if(!f){Serial.printf("BIBLE open failed %s\n",bibleBookPath(code,book).c_str());return cached;}
 const size_t len=f.size();if(len<=4){f.close();return cached;}
 uint8_t* in=(uint8_t*)heap_caps_malloc(len,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!in){f.close();return cached;}
 size_t got=0;while(got<len){int n=f.read(in+got,len-got);if(n<=0)break;got+=n;}f.close();
 const uint32_t rawLen=in[0]|(in[1]<<8)|(in[2]<<16)|((uint32_t)in[3]<<24);
 uint8_t* out=(rawLen&&rawLen<2*1024*1024)?(uint8_t*)heap_caps_malloc(rawLen,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT):nullptr;
 if(out&&got==len){const size_t n=inflateTo(out,rawLen,in+4,len-4);
  if(n==rawLen){cached.assign((const char*)out,rawLen);cachedBook=book;cachedCode=code;}else Serial.printf("BIBLE inflate failed book=%d got=%u want=%u\n",book,(unsigned)n,(unsigned)rawLen);}
 heap_caps_free(out);heap_caps_free(in);return cached;
}
static std::string bibleChapterText(int book,int chapter){return bibleChapterOf(bibleBookText(book),chapter);}
// The translations on the data partition, in the order the build script listed them.
static void loadTranslations(){
 ui.translations.clear();JsonDocument idx;if(deserializeJson(idx,readFileText("/bible/index.json")))return;
 for(JsonPairConst kv:idx.as<JsonObjectConst>()){Translation t;t.code=kv.key().c_str();auto str=[&](const char* k){const char* v=kv.value()[k].as<const char*>();return std::string(v?v:"");};
  t.name=str("name");t.shortName=str("short");t.license=str("license");t.blurb=str("blurb");t.closest=str("closest");if(LittleFS.exists(bibleBookPath(t.code,66).c_str()))ui.translations.push_back(t);}
 bool have=false;for(const auto& t:ui.translations)if(t.code==bibleCode.c_str())have=true;
 if(!have&&!ui.translations.empty())bibleCode=ui.translations[0].code.c_str();ui.bibleCode=bibleCode.c_str();
}
static void loadVerseOfDay();static bool loadBibleChapter(int book,int chapter);
// Bible characters: the index from the data partition, and a card's plate inflated into PSRAM when the card opens.
static void loadCharacters(){
 ui.characters.clear();JsonDocument j;if(deserializeJson(j,readFileText("/chars/index.json")))return;
 for(JsonObjectConst o:j.as<JsonArrayConst>()){Character ch;auto str=[&](const char* k){const char* v=o[k].as<const char*>();return std::string(v?v:"");};
  ch.id=str("id");ch.name=str("name");ch.scene=str("scene"); // the blurb, bullets and passages stay in /chars/<id>.json until the card opens (83 cards would hold 40 KB of internal RAM)
  if(!ch.name.empty())ui.characters.push_back(ch);}
 Serial.printf("CHARACTERS %u heap=%u\n",(unsigned)ui.characters.size(),ESP.getFreeHeap());
}
static bool loadCard(const Character& light,Character& out){
 out=light;JsonDocument j;if(deserializeJson(j,readFileText("/chars/"+light.id+".json")))return false;
 auto str=[&](const char* k){const char* v=j[k].as<const char*>();return std::string(v?v:"");};out.blurb=str("blurb");if(!str("scene").empty())out.scene=str("scene");
 for(JsonVariantConst b:j["bullets"].as<JsonArrayConst>()){const char* v=b.as<const char*>();if(v)out.bullets.push_back(v);}
 for(JsonVariantConst p:j["passages"].as<JsonArrayConst>()){const char* v=p.as<const char*>();if(v)out.passages.push_back(v);}
 return !out.blurb.empty();
}
// A plate file: width, height and a text length (uint16 each), the text "credit<US>passage<US>caption", then the zlib-packed 1-bit rows (tools/build_scenes.py).
static bool decodeScene(Scene& sc,const uint8_t* in,size_t len,size_t got,const std::string& id);
static bool loadSceneInto(Scene& sc,const std::string& id){
 sc=Scene{};if(id.empty())return false;File f=LittleFS.open(("/scenes/"+id+".img").c_str(),"r");if(!f)return false;
 const size_t len=f.size();if(len<=6){f.close();return false;}uint8_t* in=(uint8_t*)heap_caps_malloc(len,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!in){f.close();return false;}
 size_t got=0;while(got<len){int n=f.read(in+got,len-got);if(n<=0)break;got+=n;}f.close();
 const bool ok=decodeScene(sc,in,len,got,id);heap_caps_free(in);return ok;
}
static bool decodeScene(Scene& sc,const uint8_t* in,size_t len,size_t got,const std::string& id){
 sc=Scene{};if(len<=6)return false;
 const int w=in[0]|(in[1]<<8),h=in[2]|(in[3]<<8);const size_t tl=in[4]|(in[5]<<8),head=6+tl,rowBytes=(w+7)/8,raw=rowBytes*h;
 bool ok=false;if(w>0&&w<=480&&h>0&&h<=800&&got==len&&head<len){sc.bits.resize(raw);const size_t n=inflateTo(sc.bits.data(),raw,in+head,len-head);ok=n==raw;
  if(ok){sc.w=w;sc.h=h;sc.id=id;std::string t((const char*)in+6,tl);size_t a=t.find('\x1f'),b=a==std::string::npos?a:t.find('\x1f',a+1);
   sc.credit=t.substr(0,a);if(a!=std::string::npos)sc.passage=t.substr(a+1,b==std::string::npos?std::string::npos:b-a-1);if(b!=std::string::npos)sc.caption=t.substr(b+1);}
  else sc.bits.clear();}
 Serial.printf("SCENE %s %dx%d ok=%d\n",id.c_str(),w,h,ok);return ok;
}
static bool loadScene(const std::string& id){return loadSceneInto(ui.scene,id);}
// Today's picture: the devotional file's own choice, else the plate tools/pick_scenes.py chose for the day's verse (/scenes/days.json).
static std::string daySceneId(){
 if(ui.devotional.valid&&ui.devotional.day==dayOfYear()&&!ui.devotional.scene.empty())return ui.devotional.scene;
 JsonDocument j;if(deserializeJson(j,readFileText("/scenes/days.json")))return "";JsonArrayConst t=j["table"].as<JsonArrayConst>();if(t.size()==0)return "";const char* s=t[dayOfYear()%t.size()].as<const char*>();return s?s:"";
}
static void loadDayScene(){const std::string id=daySceneId();if(ui.dayScene.w>0&&ui.dayScene.id==id)return;loadSceneInto(ui.dayScene,id);}
static void openDevotionalPage();
static void openCharacter(){ui.page=Page::Character;ui.selected=0;if(ui.characterIndex<(int)ui.characters.size()){loadCard(ui.characters[ui.characterIndex],ui.card);loadScene(ui.card.scene);}dirty=true;}
static bool openCharacterNamed(std::string name){ // "tell me about Moses": the card whose name contains the words, or whose words the name contains
 for(auto& ch:name)ch=tolower((unsigned char)ch);if(name.empty())return false;
 for(size_t i=0;i<ui.characters.size();i++){std::string n=ui.characters[i].name;for(auto& ch:n)ch=tolower((unsigned char)ch);if(n.find(name)!=std::string::npos||name.find(n)!=std::string::npos){ui.characterIndex=i;openCharacter();return true;}}
 return false;
}
// Pokedex: the index from /dex/index.json; a card, its plate and its cry are read from /dex/dex.bin when it opens.
// Off until someone turns it on in Settings: the empty index hides the launcher bar, the pages and the voice action,
// and frees its memory. Settings offers it only on a board that has the files.
static void loadPokedex(){
 std::vector<DexEntry>().swap(ui.dex);std::vector<uint8_t>().swap(ui.dexIcons);
 ui.dexOnBoard=fsOK&&LittleFS.exists("/dex/index.json");ui.dexOn=prefs.getBool("dex",false);
 if(!ui.dexOnBoard||!ui.dexOn){Serial.printf("POKEDEX off on_board=%d\n",ui.dexOnBoard);return;}
 JsonDocument j;if(!deserializeJson(j,readFileText("/dex/index.json")))ui.dex=decodeDexIndex(j.as<JsonVariantConst>());
 if(!ui.dex.empty()){File f=LittleFS.open("/dex/icons.bin","r");if(f){ui.dexIcons.resize(f.size());if(f.read(ui.dexIcons.data(),ui.dexIcons.size())!=(int)ui.dexIcons.size())ui.dexIcons.clear();f.close();}} // the list's sprites, about 43 KB
 Serial.printf("POKEDEX %u icons=%u heap=%u\n",(unsigned)ui.dex.size(),(unsigned)ui.dexIcons.size(),ESP.getFreeHeap());
}
static int pendingCry=0;static std::string pendingCrySay; // queued from the loop, after the key handler, so leaving a page does not cut it off
static void openPokemon(int index,bool cry,const std::string& say=""){
 if(index<0||index>=(int)ui.dex.size())return;ui.dexIndex=index;ui.page=Page::Pokemon;ui.selected=0;const int n=ui.dex[index].n;
 size_t len=0;uint8_t* card=readDexPart(n,DEX_CARD,len);JsonDocument j;
 if(!card||deserializeJson(j,(const char*)card,len)||!decodeDexCard(j.as<JsonVariantConst>(),ui.dexCard))ui.dexCard=DexCard{};heap_caps_free(card);
 uint8_t* plate=readDexPart(n,DEX_PLATE,len);if(!plate||!decodeScene(ui.dexArt,plate,len,len,"dex "+std::to_string(n)))ui.dexArt=Scene{};heap_caps_free(plate);
 if(cry){pendingCry=n;pendingCrySay=say;}dirty=true;
}
static void queuePendingCry(){
 if(!pendingCry||audio::playing()||audio::recording())return;
 static VoiceJob job;memset(&job,0,sizeof(job));job.cry=pendingCry;
 if(!pendingCrySay.empty()&&speakReplies&&!voiceKey.isEmpty()&&ui.online){snprintf(job.say,sizeof(job.say),"%s",pendingCrySay.c_str());snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());}
 if(xQueueSend(voiceQueue,&job,0)==pdTRUE){pendingCry=0;pendingCrySay.clear();}
}
// Reader text size: re-paginate the open chapter and stay on the verse that was at the top.
static void setTextSize(int size){
 size=size<0?2:size>2?0:size;if(size==ui.textSize)return;
 const int firstVerse=ui.bible.pages.empty()?0:ui.bible.pages[std::min(ui.bible.page,(int)ui.bible.pages.size()-1)].firstVerse;
 ui.textSize=size;prefs.putInt("textsz",size);loadBibleChapter(ui.bible.book,ui.bible.chapter);ui.bible.page=firstVerse>0?biblePageOf(ui.bible.pages,firstVerse):0;saveBiblePos();dirty=true;
}
static void loadSample(){const auto vs=bibleVerses(bibleChapterText(43,3));ui.sample.clear();for(int v=16;v<=18&&v<=(int)vs.size();v++)ui.sample+=vs[v-1]+"\n";}
// The devotional's cached verse text in the current translation (the cache may hold another version's wording).
static void refreshDevotionalVerse(){
 if(!ui.devotional.valid||!ui.devotional.ref.valid())return;const auto vs=bibleVerses(bibleChapterText(ui.devotional.ref.book,ui.devotional.ref.chapter));
 if(ui.devotional.ref.verse>=1&&ui.devotional.ref.verse<=(int)vs.size()&&ui.devotional.verse!=vs[ui.devotional.ref.verse-1]){ui.devotional.verse=vs[ui.devotional.ref.verse-1];prefs.putString("devo",encodeDevotional(ui.devotional).c_str());}
}
// Switch translations: same book, chapter and verse everywhere, new wording.
static void setTranslation(const std::string& code){
 if(code==bibleCode.c_str())return;bibleCode=code.c_str();prefs.putString("bibletr",bibleCode);ui.bibleCode=code;loadSample(); // "bible" is the reading position
 const int page=ui.bible.page;loadBibleChapter(ui.bible.book,ui.bible.chapter);ui.bible.page=std::min(page,std::max(0,(int)ui.bible.pages.size()-1));
 refreshDevotionalVerse();loadVerseOfDay();if(ui.page==Page::Launcher)buildLauncher();dirty=true;Serial.printf("BIBLE translation=%s\n",bibleCode.c_str());
}
static void saveBiblePos(){prefs.putUInt("bible",((uint32_t)ui.bible.book<<16)|((uint32_t)ui.bible.chapter<<8)|(uint32_t)std::min(ui.bible.page,255));}
static String pagesCode; // the translation the reader's pages were built from
static bool loadBibleChapter(int book,int chapter){
 BibleRef r;r.book=book;r.chapter=chapter;if(!r.valid())return false;
 const std::string text=bibleChapterText(book,chapter);
 ui.bible.book=book;ui.bible.chapter=chapter;ui.bible.verse=0;ui.bible.page=0;
 const int face=ui.textSize<0?1:ui.textSize>2?1:ui.textSize;
 ui.bible.pages=text.empty()?std::vector<BiblePage>{}:paginateBible(bibleVerses(text),[face](const std::string& s){return readWidthFace(face,s);},456,READ_FACES[face].linesPerPage);
 pagesCode=text.empty()?"":bibleCode; // which translation these pages show
 Serial.printf("BIBLE %s %s pages=%u bytes=%u\n",bibleRefLabel(r).c_str(),bibleCode.c_str(),(unsigned)ui.bible.pages.size(),(unsigned)text.size());
 return !ui.bible.pages.empty();
}
// Opens the reader at a reference (book 0 = the saved position); a verse lands on its page, highlighted.
static void openBible(const BibleRef& r){
 if(r.valid()){if(ui.bible.book!=r.book||ui.bible.chapter!=r.chapter||ui.bible.pages.empty()||pagesCode!=bibleCode)loadBibleChapter(r.book,r.chapter);ui.bible.page=r.verse>0?biblePageOf(ui.bible.pages,r.verse):0;ui.bible.verse=r.verse;}
 else if(ui.bible.pages.empty()||pagesCode!=bibleCode)loadBibleChapter(ui.bible.book,ui.bible.chapter);
 ui.page=Page::Bible;ui.selected=0;saveBiblePos();dirty=true;
}
// Next or previous page, rolling into the neighbouring chapter (and book) at either end.
static void bibleStep(int step){
 BibleView& b=ui.bible;b.verse=0;const int pages=std::max(1,(int)b.pages.size());
 if(step>0&&b.page+1<pages)b.page++;
 else if(step<0&&b.page>0)b.page--;
 else{int book=b.book,chapter=b.chapter+step;
  if(chapter<1){book=book>1?book-1:BIBLE_BOOKS;chapter=bibleBooks[book-1].chapters;}
  else if(chapter>bibleBooks[book-1].chapters){book=book<BIBLE_BOOKS?book+1:1;chapter=1;}
  loadBibleChapter(book,chapter);b.page=step>0?0:std::max(0,(int)b.pages.size()-1);}
 saveBiblePos();dirty=true;
}
// Opening a page with a READ ALOUD button starts the TLS handshake early, so the press itself is quicker.
static void warmVoice(){if(voiceKey.isEmpty()||!ui.online)return;static VoiceJob job;memset(&job,0,sizeof(job));job.warm=true;xQueueSend(voiceQueue,&job,0);}
static uint32_t nextDevotional=0;static bool devotionalPending=false;
// Today's entry in the local library index (hash), refreshed after a sync and at a new day.
static std::string devoHashToday;static bool devoHaveToday=false;
static void refreshDevoHash(){tm lt{};time_t t=time(nullptr);localtime_r(&t,&lt);JsonDocument idx;deserializeJson(idx,readFileText("/devo/index.json"));const char* h=idx[devotionalDayKey(lt.tm_mon+1,lt.tm_mday)].as<const char*>();devoHashToday=h?h:"";devoHaveToday=LittleFS.exists(devotionalLocalPath(lt.tm_mon+1,lt.tm_mday).c_str());}
// Stale: nothing for today, a model-written one while the library now has today's file, or a file that changed since.
static bool devotionalStale(){if(!ui.devotional.valid||ui.devotional.day!=dayOfYear())return true;if(ui.devotional.fromFile)return ui.devotional.hash!=devoHashToday;return devoHaveToday;}
static bool devotionalWantsFile(){return false;}
static void warmVoice();
static void openDevotionalPage(){ui.page=Page::Devotional;ui.selected=0;if(devotionalStale())nextDevotional=0;loadDayScene();warmVoice();}
static uint32_t nextDevoSync=0;static bool devoSyncPending=false;static const int64_t DEVO_SYNC_S=6*3600;
static bool devoSyncDue(){return time(nullptr)-prefs.getLong64("devosync",0)>DEVO_SYNC_S;}
static void requestDevoSync(){if(requestBusy||!ui.online||!ui.clockValid)return;FetchRequest r{};r.devoSync=true;if(xQueueSend(requestQueue,&r,0)==pdTRUE){requestBusy=true;nextDevoSync=millis()+1800000;}}
static void requestDevotional(){
 if(requestBusy||!ui.online||!ui.clockValid||!ui.votd.valid())return;
 FetchRequest r{};r.devotional=true;r.feed=devotionalWantsFile();r.book=ui.votd.book;r.chapter=ui.votd.chapter;r.verse=ui.votd.verse;snprintf(r.key,sizeof(r.key),"%s",voiceKey.c_str());
 if(xQueueSend(requestQueue,&r,0)==pdTRUE){requestBusy=true;ui.devotionalLoading=!ui.devotional.valid;nextDevotional=millis()+(r.feed?7200000:600000);if(ui.page==Page::Devotional)dirty=true;}
}
static void loadVerseOfDay(){
 const BibleRef r=verseOfDay(ui.clockValid?dayOfYear():0);const auto verses=bibleVerses(bibleChapterText(r.book,r.chapter));
 if(r.verse>=1&&r.verse<=(int)verses.size()){ui.votd=r;ui.votdText=verses[r.verse-1];}else{ui.votd=BibleRef{};ui.votdText.clear();}
 // Today's devotional file names the verse of the day; the table is only the fallback.
 const Devotional& d=ui.devotional;if(d.valid&&d.fromFile&&d.day==dayOfYear()&&d.ref.valid()&&!d.verse.empty()){ui.votd=d.ref;ui.votdText=d.verse;}
}
static void goHome(){ui.page=Page::Home;ui.selected=ui.tab;ui.filter.clear();ui.detailFromHome=false;buildRecent();dirty=true;}
// Open a team's page, remembering where to return.
static void openTeam(const Team& team,Page from,const std::string& gameId){
 ui.origin={from,ui.league,ui.date,gameId,ui.feed};
 ui.filter=team.id;ui.filterName=team.name;ui.page=Page::Games;loadView();ensureStandings(ui.league,isCollege(ui.league)?teamConference(team.id):"");
}
// Rocker held: start listening, or explain why voice cannot run right now.
static void startVoice(){
 ui.voice=VoiceState::Error;voiceRecorded=false;ui.voiceNote.clear();
 if(!ui.online)ui.voiceNote="VOICE NEEDS INTERNET";
 else if(!ui.clockValid)ui.voiceNote="WAITING FOR THE CLOCK";
 else if(voiceKey.isEmpty())ui.voiceNote="ADD A VOICE KEY IN WI-FI SETUP";
 else if(!audio::available())ui.voiceNote="MICROPHONE NOT FOUND";
 else if(!audio::startRecording())ui.voiceNote="COULD NOT START THE MIC";
 else{ui.voice=VoiceState::Listening;VoiceJob warm{};warm.warm=true;xQueueSend(voiceQueue,&warm,0);} // handshake while they talk
 dirty=true;
}
// Rocker released: send the clip, or return to the previous page.
static void finishVoice(){
 if(ui.voice==VoiceState::Listening){
  uint8_t* pcm=nullptr;size_t n=audio::stopRecording(&pcm);voiceRecorded=true;ui.voiceNote.clear();
  if(n<audio::SAMPLE_RATE*2*2/5){heap_caps_free(pcm);ui.voice=VoiceState::Error;ui.voiceNote="TOO SHORT - HOLD WHILE YOU TALK";}
  else{
   auto cut=trimSilence((const int16_t*)pcm,n/2,audio::SAMPLE_RATE);
   if(cut.first)memmove(pcm,pcm+cut.first*2,cut.second*2);
   Serial.printf("VOICE clip %u -> %u bytes after trimming silence\n",(unsigned)n,(unsigned)(cut.second*2));n=cut.second*2;
   static VoiceJob job;memset(&job,0,sizeof(job));job.pcm=pcm;job.len=n;job.dex=!ui.dex.empty();job.speak=speakReplies;snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());snprintf(job.weather,sizeof(job.weather),"%s",weatherSpeech(ui.weather).c_str());job.votdBook=ui.votd.book;job.votdChapter=ui.votd.chapter;job.votdVerse=ui.votd.verse;if(ui.devotional.valid)snprintf(job.say,sizeof(job.say),"%s",devotionalSpeech(ui.devotional).c_str());
   std::string favs;for(const auto& f:ui.favorites){std::string line=std::to_string(f.league)+"|"+f.name+"\n";if(favs.size()+line.size()>=sizeof(job.favorites))break;favs+=line;}
   snprintf(job.favorites,sizeof(job.favorites),"%s",favs.c_str());
   if(xQueueSend(voiceQueue,&job,0)==pdTRUE)ui.voice=VoiceState::Thinking;else{heap_caps_free(pcm);ui.voice=VoiceState::Error;ui.voiceNote="STILL BUSY WITH THE LAST QUESTION";}
  }
 }else if(ui.voice==VoiceState::Error&&!voiceRecorded){ui.page=ui.returnPage;ui.voice=VoiceState::Idle;}
 dirty=true;
}
// A short rising chime from the speaker: the phone has joined, or the board is online. Setup has no internet for spoken words.
static void chime(){
 if(!audio::available()||audio::playing())return;
 const uint32_t rate=12000;const int notes[3]={880,1175,1568},ms[3]={90,90,170};size_t total=0;for(int n=0;n<3;n++)total+=rate*ms[n]/1000;
 int16_t* pcm=(int16_t*)malloc(total*2);if(!pcm)return;size_t at=0;
 for(int n=0;n<3;n++){const size_t len=rate*ms[n]/1000;for(size_t i=0;i<len;i++){const double env=std::min({1.0,i/60.0,(len-1-i)/60.0});pcm[at++]=(int16_t)(7000*env*sin(2*M_PI*notes[n]*i/rate));}}
 audio::play((const uint8_t*)pcm,total*2,rate);free(pcm);
}
static void stopAP(){dns.stop();server.stop();WiFi.softAPdisconnect(true);WiFi.mode(WIFI_STA);WiFi.setSleep(true);ui.ap=false;ui.apClients=0;scanning=false;dirty=true;}
static String htmlEscape(const String& in){String out;for(size_t i=0;i<in.length();i++){const char c=in[i];if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='"')out+="&quot;";else if(c=='\'')out+="&#39;";else out+=c;}return out;}
// The networks in range, one row per name (the strongest of its access points), strongest first.
static void collectScan(int n){
 nets.clear();
 for(int i=0;i<n;i++){const String name=WiFi.SSID(i);if(name.isEmpty())continue;const int rssi=WiFi.RSSI(i);
  bool seen=false;for(auto& k:nets)if(k.ssid==name){seen=true;if(rssi>k.rssi){k.rssi=rssi;k.channel=WiFi.channel(i);k.open=WiFi.encryptionType(i)==WIFI_AUTH_OPEN;}break;}
  if(!seen)nets.push_back({name,rssi,(int)WiFi.channel(i),WiFi.encryptionType(i)==WIFI_AUTH_OPEN});}
 std::sort(nets.begin(),nets.end(),[](const NetInfo& x,const NetInfo& y){return x.rssi>y.rssi;});if(nets.size()>12)nets.resize(12);
 WiFi.scanDelete();Serial.printf("SCAN networks=%d listed=%u top=\"%s\" ch=%d\n",n,(unsigned)nets.size(),nets.empty()?"":nets[0].ssid.c_str(),nets.empty()?0:nets[0].channel);
}
static String portalPage(){
 String page=FPSTR(SETUP_PAGE),rows,options;
 for(size_t i=0;i<nets.size();i++){const auto& k=nets[i];const String name=htmlEscape(k.ssid);
  const bool current=ssid.length()&&k.ssid==ssid.c_str();if(current)page.replace("id=\"picknone\" disabled selected","id=\"picknone\" disabled"); // changing networks: the one the board is on starts chosen
  rows+="<option value=\""+name+"\" data-open=\""+(k.open?"1":"0")+"\""+(current?" selected":"")+">"+name+"  "+(k.rssi>=-55?"&#9679;&#9679;&#9679;":k.rssi>=-67?"&#9679;&#9679;&#9675;":"&#9679;&#9675;&#9675;")+"</option>";}
 for(int i=0;i<5;i++)options+="<option value=\""+String(i)+"\""+(tz==zones[i]?" selected":"")+">"+zoneLabels[i]+"</option>";
 page.replace("{{NETS}}",rows);page.replace("{{ZONES}}",options);
 page.replace("id=\"zone\">",String("id=\"zone\" data-saved=\"")+(tz.length()?"1":"0")+"\">"); // a saved zone wins over the phone's
 page.replace("{{KEYNOTE}}",voiceKey.length()?"A voice key is already saved on Pockle. Leave this blank to keep it.":"Optional: spoken answers need one.");
 page.replace("{{LOC}}",htmlEscape(prefs.getString("locq","")));
 if(nets.empty()){page.replace("id=\"picknone\" disabled selected","id=\"picknone\" disabled");page.replace("id=\"pickother\"","id=\"pickother\" selected");}
 return page;
}
static void logRequest(){Serial.printf("PORTAL %s http://%s%s\n",server.method()==HTTP_POST?"POST":"GET",server.hostHeader().c_str(),server.uri().c_str());}
static const char* const CAPTIVE_URI=SETUP_URL; // DHCP option 114: phones that honor it open the setup page without probing
static void startAP(){
 connectionFailed=false;finishSetup=false;
 if(ui.ap)stopAP();WiFi.mode(WIFI_AP_STA);
 char suffix[5];snprintf(suffix,sizeof(suffix),"%04X",(unsigned)(ESP.getEfuseMac()&0xffff));ui.apName=std::string("Pockle-")+suffix;
 { // one hotspot password per board, made once and kept: phones remember the network, and a card can carry the code
  String saved=prefs.getString("appass","");if(saved.length()<8){char secret[13];snprintf(secret,sizeof(secret),"play%08x",(unsigned)esp_random());saved=secret;prefs.putString("appass",saved);}
  ui.apPass=saved.c_str();}
 WiFi.setSleep(false); // a sleeping radio drops hotspot beacons while the board is also on the home network
 collectScan(WiFi.scanNetworks(false,false,false,120)); // before the hotspot opens: a scan with a phone attached would stall it
 const int channel=WiFi.status()==WL_CONNECTED?WiFi.channel():nets.empty()?1:nets[0].channel; // the hotspot sits on the likely home network's channel so the join does not hop
 if(!WiFi.softAP(ui.apName.c_str(),ui.apPass.c_str(),channel)){ui.notice="Could not start setup. Restart and retry.";return;}
 if(esp_netif_t* ap=WiFi.AP.netif()){esp_netif_dhcps_stop(ap);const esp_err_t e=esp_netif_dhcps_option(ap,ESP_NETIF_OP_SET,ESP_NETIF_CAPTIVEPORTAL_URI,(void*)CAPTIVE_URI,strlen(CAPTIVE_URI));esp_netif_dhcps_start(ap);Serial.printf("AP %s ch=%d captive-uri=%d\n",ui.apName.c_str(),channel,(int)e);}
 dns.start(53,"*",WiFi.softAPIP());
 server.on("/",HTTP_GET,[]{logRequest();server.send(200,"text/html",portalPage());});
 server.on("/scan",HTTP_GET,[]{logRequest();if(!scanning){WiFi.scanNetworks(true,false,false,120);scanning=true;}server.send(200,"text/html",F("<!doctype html><meta http-equiv='refresh' content='4;url=/'><meta name='viewport' content='width=device-width,initial-scale=1'><body style='font:17px ui-rounded,system-ui,sans-serif;background:#fffbf0;color:#1f1a4d;padding:40px 24px;font-weight:700'>Scanning for networks...</body>"));});
 server.on("/status",HTTP_GET,[]{logRequest();
  JsonDocument d;
  bool online=WiFi.status()==WL_CONNECTED&&!connectionPending;
  d["state"]=online?"connected":connectionFailed?"failed":"connecting";
  d["clockReady"]=ui.clockValid;
  d["message"]="Check the Wi-Fi name and password. Use a 2.4 GHz network and keep Pockle near your router.";
  String body;serializeJson(d,body);server.sendHeader("Cache-Control","no-store");server.send(200,"application/json",body);
 });
 server.on("/done",HTTP_POST,[]{logRequest();server.send(200,"text/plain","Setup complete");finishSetup=true;finishAt=millis()+1000;});
 server.on("/save",HTTP_POST,[]{logRequest();
  String s=server.arg("pick"),p=server.arg("password");if(s.isEmpty())s=server.arg("ssid");s.trim();int zone=server.arg("zone").toInt(); // a tapped network, else the typed name
  if(s.length()==0||s.length()>32||p.length()>63||zone<0||zone>4){server.send(400,"text/plain","Check the network name, password, and timezone.");return;}
  ssid=s;password=p;tz=zones[zone];prefs.putString("ssid",ssid);prefs.putString("pass",password);prefs.putString("tz",tz);
  String key=server.arg("key");key.trim();if(key.length()){voiceKey=key;prefs.putString("orkey",voiceKey);}
  String loc=server.arg("loc");loc.trim();if(loc.length())setLocation(loc);
  setenv("TZ",tz.c_str(),1);tzset();
  // Bootstrap UTC from the user's phone if NTP is blocked by the local network.
  int64_t browserEpoch=strtoll(server.arg("epoch").c_str(),nullptr,10);
  if(browserEpoch>=1700000000LL&&browserEpoch<4102444800LL){timeval tv{(time_t)browserEpoch,0};settimeofday(&tv,nullptr);ui.clockValid=true;writeRtc();}
  // Send the page before changing radio channels. Allow a full connection attempt.
  connectionPending=true;connectionFailed=false;connectionStarted=millis();beginAt=millis()+750;
  nextReconnect=millis()+45000;disconnectReason=0;
  ui.notice="Connecting... check this screen in a moment.";dirty=true;
  server.send(200,"text/html",CONNECTION_PAGE);
 });
 server.onNotFound([]{logRequest();server.sendHeader("Location",SETUP_URL,true);server.send(302,"text/plain","");});server.begin();
 ui.ap=true;ui.joined=false;ui.apClients=0;apStarted=millis();ui.notice="Setup stays open for 10 minutes.";ui.page=Page::Wifi;ui.selected=0;dirty=true;
}
// The power journal: one line per boot and per sleep (clock, event, battery, seconds awake), kept on the
// data partition and trimmed to its newest half past 24 KB, so a drain can be read back over USB (`E`).
static void powerLog(const char* event){
 if(!fsOK)return;char line[96];snprintf(line,sizeof(line),"%lld %s bat=%d awake=%lus\n",(long long)time(nullptr),event,batteryPercent(),(unsigned long)(millis()/1000));
 {File f=LittleFS.open("/power.log",FILE_APPEND);if(!f)return;f.print(line);const size_t size=f.size();f.close();if(size<24*1024)return;}
 File f=LittleFS.open("/power.log",FILE_READ);if(!f)return;String keep;f.seek(f.size()/2);f.readStringUntil('\n');while(f.available())keep+=f.readStringUntil('\n')+"\n";f.close();
 File w=LittleFS.open("/power.log",FILE_WRITE);if(w){w.print(keep);w.close();}
}
static void sleepScreen(bool scheduled=false){
 ui.now=time(nullptr);loadDayScene();renderer.sleepVerse(ui);
 canvas.fillRect(0,0,480,52,0);canvas.setTextColor(1);canvas.setTextSize(2);
 const std::string top="ASLEEP - PRESS ANY BUTTON";canvas.setCursor(240-int(top.size())*6,5);canvas.print(top.c_str());
 std::string line=scheduled?"SINCE "+clockLabel(ui.now)+" - BACK AT 6:30":"ASLEEP SINCE "+clockLabel(ui.now);int b=batteryPercent();if(b>=0)line+=" - BATTERY "+std::to_string(b)+"%";
 canvas.setCursor(240-int(line.size())*6,28);canvas.print(line.c_str());
 applyTheme(canvas.getBuffer());
 if(scheduled&&ui.clockValid)esp_sleep_enable_timer_wakeup((uint64_t)secondsUntilWake()*1000000ULL);
 powerLog(scheduled?"sleep night":"sleep button");
 EPD_3IN97_WaitIdle();panelPending=false;
 EPD_3IN97_Init();EPD_3IN97_Display_Base(canvas.getBuffer());EPD_3IN97_Sleep();panelPower(false);
 WiFi.disconnect(true);powerDownForSleep();armWakeButtons();delay(100);esp_deep_sleep_start();
}
// Leave the current page on the panel with a banner explaining it is asleep, then sleep
// until a button, the 15-minute refresh, or 6:30 am when it is night.
static bool forcedSleep=false; // set when the awake cap, not quiet, is sending the board to sleep
static void idleSleep(){
 ui.battery=batteryPercent();ui.now=time(nullptr);loadDayScene();renderer.sleepVerse(ui);
 canvas.fillRect(0,0,480,52,0);canvas.setTextColor(1);canvas.setTextSize(2);
 const std::string top="PRESS ANY BUTTON FOR LATEST";canvas.setCursor(240-int(top.size())*6,5);canvas.print(top.c_str());
 std::string line="ASLEEP SINCE "+clockLabel(ui.now);int b=batteryPercent();if(b>=0)line+=" - BATTERY "+std::to_string(b)+"%";
 canvas.setCursor(240-int(line.size())*6,28);canvas.print(line.c_str());
 applyTheme(canvas.getBuffer());EPD_3IN97_WaitIdle();panelPending=false;EPD_3IN97_Display_Partial(canvas.getBuffer(),shown);
 if(shown)memcpy(shown,canvas.getBuffer(),48000);
 EPD_3IN97_Sleep();panelPower(false);rtcTab=ui.tab;rtcSleeps++;
 // Asleep, the panel shows the verse of the day, so scores need no refreshing until a button wakes it:
 // the only timed wake is 6:30 am (devotional, verse, weather, update check, and a full score refresh).
 const int64_t secs=secondsUntilWake();
 Serial.printf("SLEEP idle: wake at 6:30 in %llds (%.1f h) battery=%d%%\n",(long long)secs,secs/3600.0,b);powerLog(forcedSleep?"sleep forced":"sleep idle");
 WiFi.disconnect(true);esp_sleep_enable_timer_wakeup((uint64_t)secs*1000000ULL);powerDownForSleep();armWakeButtons();delay(100);esp_deep_sleep_start();
}
static void goBack(){
 if(ui.page==Page::Games&&!ui.filter.empty()){ // leave a team page the way it was entered
  Origin o=ui.origin;ui.filter.clear();ui.filterName.clear();
  if(o.page==Page::Detail){ui.league=o.league;ui.date=o.date;ui.feed=o.feed;loadView();
   auto it=std::find_if(ui.snapshot.games.begin(),ui.snapshot.games.end(),[&](const Game& g){return g.id==o.gameId;});
   if(it!=ui.snapshot.games.end()){ui.gameIndex=it-ui.snapshot.games.begin();ui.page=Page::Detail;}
  }
  else goHome();
  dirty=true;return;
 }
 switch(ui.page){
 case Page::Games:goHome();break;
 case Page::Detail:if(ui.detailFromHome){const int keep=ui.gameIndex;const std::string id=ui.snapshot.games.size()>(size_t)keep?ui.snapshot.games[keep].id:"";goHome();
   if(ui.tab>0){const GamesLayout L=layoutGames(ui);for(size_t p=0;p<L.ids.size();p++)if(ui.snapshot.games[L.ids[p]].id==id){ui.selected=p+HOME_ROW;break;}}
   else for(size_t i=0;i<ui.recent.size();i++)if(ui.recent[i].game.id==id){ui.selected=HOME_ALL_ROW+i;break;}
   break;}
  ui.page=Page::Games;ui.selected=0;break;
 case Page::Date:ui.page=Page::Games;ui.selected=0;break;
 case Page::Wifi:if(ui.ap&&ui.joined){stopAP();goLauncher();}else if(wifiFromLauncher)goLauncher(ui.wifiPrompt?LAUNCH_WIFI:-1);else{ui.page=Page::Settings;ui.selected=0;}break; // BOOT after a successful setup: straight to the home screen
 case Page::Standings:{Origin o=ui.origin;ui.standingsWant.clear();
  if(o.page==Page::Games&&!ui.filter.empty()){ui.origin={Page::Home,o.league,o.date,"",o.feed};ui.league=o.league;ui.date=o.date;ui.feed=o.feed;ui.page=Page::Games;loadView();}
  else goHome();break;}
 case Page::Voice:ui.page=ui.returnPage==Page::Voice?Page::Launcher:ui.returnPage;ui.voice=VoiceState::Idle;if(ui.page==Page::Home)buildRecent();else if(ui.page==Page::Launcher)buildLauncher();break;
 case Page::Home:goLauncher(LAUNCH_TAB0+ui.tab);break;
 case Page::Settings:goLauncher(LAUNCH_GEAR);break;
 case Page::BibleHome:goLauncher(LAUNCH_BIBLE);break;
 case Page::Devotional:stopSpeaking();goLauncher(LAUNCH_BIBLE);break;
 case Page::Weather:goLauncher(LAUNCH_WEATHER);break;
 case Page::Schedule:goLauncher(LAUNCH_TAB0+ui.tab);break;
 case Page::Update:if(!updateBusy&&!restartAt){ui.page=Page::Settings;ui.selected=8;}break;
 case Page::Translation:ui.page=translationFrom;ui.selected=translationFromSel;break;
 case Page::TextSize:ui.page=Page::BibleHome;ui.selected=5;break;
 case Page::Characters:ui.page=Page::BibleHome;ui.selected=3;break;
 case Page::Character:ui.scene=Scene{};ui.card=Character{};ui.page=Page::Characters;ui.selected=ui.characterIndex;break;
 case Page::Pokedex:goLauncher(LAUNCH_POKEDEX);break;
 case Page::Pokemon:pendingCry=0;ui.dexArt=Scene{};ui.dexCard=DexCard{};ui.page=Page::Pokedex;ui.selected=ui.dexIndex;break;
 case Page::Launcher:break;
 case Page::Bible:ui.page=Page::BibleHome;ui.selected=0;break;
 case Page::BibleBooks:ui.page=Page::Bible;ui.selected=0;break;
 case Page::BibleChapters:ui.page=Page::BibleBooks;break;
 default:goHome();break;
 }dirty=true;
}
static void keyActionInner(const Key& k);
static void keyAction(const Key& k){const Page before=ui.page;keyActionInner(k);if(ui.page!=before){if(speakState)stopSpeaking();ui.readPaused=false;}} // leaving a page ends whatever it was reading
static void keyActionInner(const Key& k){
 if(k.button==2&&k.event==ButtonEvent::Hold){if(ui.page!=Page::Voice){ui.returnPage=ui.page;ui.page=Page::Voice;}startVoice();return;}
 if(k.button==2&&k.event==ButtonEvent::ReleaseHold){if(ui.page==Page::Voice)finishVoice();return;}
 if(k.button==3&&k.event==ButtonEvent::Hold){Serial.println("KEY boot held: sleeping on release");return;} // the sleep waits for the release, or the still-pressed button would wake it at once
 if(k.button==3&&k.event==ButtonEvent::ReleaseHold){if(ui.page==Page::Voice||ui.ap)return;stopSpeaking();idleSleep();return;}
 if(k.event!=ButtonEvent::Click)return;
 if(ui.page==Page::Voice&&(ui.voice==VoiceState::Listening||ui.voice==VoiceState::Thinking))return;
 Serial.printf("KEY %d\n",k.button);
 if(k.button==3){goBack();return;}
 if(ui.page==Page::Voice){ // an answer can open the league or team it was about
  if(k.button==2&&ui.voice==VoiceState::Answer&&(ui.voiceLeague>=0||!ui.voiceTeamId.empty())){
   const std::string today=ui.clockValid?localDate(time(nullptr)):ui.date;ui.voice=VoiceState::Idle;
   ui.league=ui.voiceLeague>=0?ui.voiceLeague:ui.league;ui.date=today;ui.feed=true;followToday=true;ui.filter.clear();
   if(!ui.voiceTeamId.empty()){Team t;t.id=ui.voiceTeamId;t.name=ui.voiceTeamName;openTeam(t,Page::Home,"");}
   else{ui.page=Page::Games;loadView();}
   dirty=true;
  }
  return;
 }
 if(k.button<2){int step=k.button==0?-1:1;
  // An empty day has nothing to move between; a press must still do something visible.
  if(ui.page==Page::Games&&ui.filter.empty()&&visibleGames(ui).empty()){ui.page=Page::Date;ui.dateOffset=step;dirty=true;return;}
  if(ui.page==Page::Games&&ui.feed&&ui.filter.empty()&&!visibleGames(ui).empty()){ // page bar at the top: enter/leave the current page
   const GamesLayout L=layoutGames(ui);
   if(ui.selected==0&&step==1){ui.selected=L.firstGame(ui.listPage)+1;dirty=true;return;}
   if(ui.selected>0&&step==-1){int p=L.pageOf(ui.selected-1);if(ui.selected-1==L.firstGame(p)){ui.listPage=p;ui.selected=0;dirty=true;return;}}
   if(ui.selected>0&&step==1&&ui.selected==(int)L.ids.size()){ui.listPage=0;ui.selected=0;dirty=true;return;} // past the last game: back to the bar, page 1
  }
  if(ui.page==Page::Standings){if(ui.standingsAlt>=0)std::swap(ui.standingsGroup,ui.standingsAlt);dirty=true;return;}
  if(ui.page==Page::Launcher){const int n=launcherCount(ui);do ui.selected=(ui.selected+step+n)%n;while(!launcherHas(ui,ui.selected)); // stops not showing are skipped
   if(ui.selected>=LAUNCH_TAB0&&ui.selected<LAUNCH_GEAR&&ui.selected-LAUNCH_TAB0!=ui.tab){ui.tab=ui.selected-LAUNCH_TAB0;ui.listPage=0;buildLauncher();} // landing on a tab switches the list
   dirty=true;return;}
  if(ui.page==Page::Weather)return;
  if(ui.page==Page::Schedule){ui.listPage=std::max(0,ui.listPage+step);dirty=true;return;} // the renderer clamps to the last page
  if(ui.page==Page::TextSize){setTextSize(ui.textSize+step);ui.selected=ui.textSize;dirty=true;return;} // live: the sample redraws in the new size
  if(ui.page==Page::Pokemon&&!ui.dex.empty()){stopSpeaking();pendingCry=0;openPokemon((ui.dexIndex+step+(int)ui.dex.size())%(int)ui.dex.size(),false);return;}
  if(ui.page==Page::Character&&!ui.characters.empty()){ui.characterIndex=(ui.characterIndex+step+(int)ui.characters.size())%(int)ui.characters.size();openCharacter();return;}
  if(ui.page==Page::Bible){bibleStep(step);return;}
  if(ui.page==Page::BibleBooks){ui.bible.pick=(ui.bible.pick+step+BIBLE_BOOKS)%BIBLE_BOOKS;dirty=true;return;}
  if(ui.page==Page::BibleChapters){const int n=bibleBooks[std::max(1,std::min(BIBLE_BOOKS,ui.bible.pickBook))-1].chapters;ui.bible.pick=(ui.bible.pick+step+n)%n;dirty=true;return;}
  if(ui.page==Page::Date)ui.dateOffset=std::max(-30,std::min(30,ui.dateOffset+step));
  if(ui.page==Page::Home){ // tabs: up/down switch; press enters the list. In the list: up from the top returns to the bar/tabs.
   const bool league=ui.tab>0;const GamesLayout L=league?layoutGames(ui):GamesLayout{};
   const int rows=league?(int)L.ids.size():(int)ui.recent.size(),firstRow=league?HOME_ROW:HOME_ALL_ROW;
   if(ui.selected<=HOME_GEAR){int t=(ui.selected+step+HOME_TABS+1)%(HOME_TABS+1);ui.selected=t;if(t<HOME_TABS&&t!=ui.tab){ui.tab=t;ui.listPage=0;buildRecent();}dirty=true;return;}
   if(league&&ui.selected==HOME_PREV){ui.selected=step>0?HOME_NEXT:ui.tab;dirty=true;return;}                       // PREV: down -> NEXT, up -> tabs
   if(league&&ui.selected==HOME_NEXT){if(step>0){int f=L.firstGame(ui.listPage);if(f>=0)ui.selected=f+HOME_ROW;}else ui.selected=HOME_PREV;dirty=true;return;} // NEXT: down -> rows, up -> PREV
   const int pos=ui.selected-firstRow;
   if(step<0){if(league){int p=L.pageOf(pos);if(pos==L.firstGame(p)){ui.listPage=p;ui.selected=HOME_NEXT;}else ui.selected--;}else ui.selected=pos==0?ui.tab:ui.selected-1;}
   else{if(pos+1>=rows){ui.selected=ui.tab;ui.listPage=0;}else ui.selected++;}
   dirty=true;return;
  }
  else {int count=1;switch(ui.page){case Page::Home:count=HOME_ALL_ROW+(int)ui.recent.size();break;case Page::Games:{count=visibleGames(ui).size()+1;if(!ui.filter.empty()){int d=-1,c=-1;if(ui.standings.league==ui.league)teamGroups(ui.standings,ui.filter,d,c);count+=(d>=0||c>=0)?(d>=0?1:0)+(c>=0?1:0):1;}}break;
   case Page::Standings:count=ui.standingsAlt>=0?2:1;break;case Page::BibleHome:count=6;break;case Page::TextSize:count=3;break;case Page::Characters:count=std::max(1,(int)ui.characters.size());break;case Page::Pokedex:count=std::max(1,(int)ui.dex.size());break;case Page::Devotional:count=devotionalLayout(ui).scrolls+3;break;case Page::Update:count=1;break;case Page::Detail:count=3;break;case Page::Settings:count=settingsCount(ui);break;case Page::Translation:count=std::max(1,(int)ui.translations.size());break;break;default:break;}ui.selected=(ui.selected+step+count)%count;
   if(ui.page==Page::Home&&ui.selected<HOME_TABS&&ui.selected!=ui.tab){ui.tab=ui.selected;buildRecent();} // landing on a tab switches the list (the gear does not)
   if(ui.page==Page::Games&&!ui.filter.empty()&&ui.selected==0)ui.selected=step>0?std::min(1,count-1):count-1; // team pages skip the phantom header slot
  }
  dirty=true;return;
 }
 switch(ui.page){
 case Page::Home:
  if(ui.selected<HOME_TABS){ // enter the list under the tab: ALL goes to its first row, a league lands on NEXT
   if(ui.tab==0){if(!ui.recent.empty())ui.selected=HOME_ALL_ROW;}
   else ui.selected=HOME_NEXT;
  }
  else if(ui.selected==HOME_GEAR){ui.page=Page::Settings;ui.selected=0;}
  else if(ui.tab>0&&(ui.selected==HOME_PREV||ui.selected==HOME_NEXT)){const GamesLayout L=layoutGames(ui);const int n=std::max(1,(int)L.pages.size());ui.listPage=(ui.listPage+(ui.selected==7?1:n-1))%n;} // PREV / NEXT
  else if(ui.tab>0){const GamesLayout L=layoutGames(ui);const int pos=ui.selected-HOME_ROW;
   if(pos>=0&&pos<(int)L.ids.size()){ui.gameIndex=L.ids[pos];ui.page=Page::Detail;ui.detailFromHome=true;ui.selected=0;}}
  else if(ui.selected<HOME_ALL_ROW+(int)ui.recent.size()){ // a recent game opens its matchup inside that league's feed
   const RecentGame rg=ui.recent[ui.selected-HOME_ALL_ROW];const int backSel=ui.selected;ui.league=rg.league;ui.filter.clear();ui.date=ui.clockValid?localDate(time(nullptr)):ui.date;ui.feed=true;followToday=true;ui.page=Page::Games;loadView();
   auto it=std::find_if(ui.snapshot.games.begin(),ui.snapshot.games.end(),[&](const Game& g){return g.id==rg.game.id;});
   if(it!=ui.snapshot.games.end()){ui.gameIndex=it-ui.snapshot.games.begin();ui.page=Page::Detail;ui.detailFromHome=true;ui.selected=0;ui.origin.gameId=std::to_string(backSel);}
   else goHome();
  }break;
 case Page::Games:
  if(!ui.filter.empty()&&ui.selected>(int)visibleGames(ui).size()){ // team page standings rows
   int d=-1,c=-1;if(ui.standings.league==ui.league)teamGroups(ui.standings,ui.filter,d,c);const int which=ui.selected-(int)visibleGames(ui).size();
   const bool conference=(d<0)||which==2;const std::string team=ui.filter,name=ui.filterName;
   ui.origin={Page::Games,ui.league,ui.date,"",ui.feed};openStandings(ui.league,team,"",teamConference(team),conference);ui.filterName=name;break;}
  if(ui.selected==0){
   if(!ui.filter.empty()){} // team pages have no header row
   else if(ui.feed){const GamesLayout L=layoutGames(ui);ui.listPage=L.pages.empty()?0:(ui.listPage+1)%(int)L.pages.size();} // page bar: next page
   else{ui.page=Page::Date;ui.dateOffset=0;}
  }
  else {auto ids=visibleGames(ui);if(ui.selected<=(int)ids.size()){ui.gameIndex=ids[ui.selected-1];ui.page=Page::Detail;ui.selected=0;}}break;
 case Page::Date:ui.date=shiftDate(ui.date,ui.dateOffset);ui.feed=false;followToday=ui.clockValid&&ui.date==localDate(time(nullptr));ui.page=Page::Games;loadView();break;
 case Page::Detail:if(ui.selected>0&&ui.gameIndex<(int)ui.snapshot.games.size()){Game g=ui.snapshot.games[ui.gameIndex];openTeam(ui.selected==1?g.away:g.home,Page::Detail,g.id);}break;
 case Page::Settings:if(ui.selected==0){wifiFromLauncher=false;startAP();}else if(ui.selected==1){upcomingForce=ALL_LEAGUES;nextFetch=0;for(int l=0;l<LEAGUES;l++)leagueFetched[l]=0;goHome();}
  else if(ui.selected==2)sleepScreen();else if(ui.selected==3){speakReplies=!speakReplies;prefs.putBool("speak",speakReplies);ui.speak=speakReplies;}else if(ui.selected==4){darkMode=!darkMode;prefs.putBool("dark",darkMode);ui.dark=darkMode;}else if(ui.selected==5){nightSleep=!nightSleep;prefs.putBool("night",nightSleep);ui.nightSleep=nightSleep;}
  else if(ui.selected==6){ // next voice, saved, and a sample line in it
   ttsVoice=TTS_VOICES[(ttsVoiceIndex(ttsVoice.c_str())+1)%TTS_VOICE_COUNT];prefs.putString("voice",ttsVoice);ui.ttsVoice=ttsVoice.c_str();
   if(!voiceKey.isEmpty()&&!audio::playing()){static VoiceJob job;memset(&job,0,sizeof(job));std::string name=ttsVoice.c_str();name[0]=toupper(name[0]);snprintf(job.say,sizeof(job.say),"Hi, I'm %s. Bears twenty seven, Eagles seven. For God so loved the world.",name.c_str());snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());xQueueSend(voiceQueue,&job,0);}}
  else if(ui.selected==7){translationFrom=Page::Settings;translationFromSel=7;ui.page=Page::Translation;ui.selected=0;for(size_t i=0;i<ui.translations.size();i++)if(ui.translations[i].code==bibleCode.c_str())ui.selected=i;}
  else if(ui.selected==8)requestUpdate(true);
  else if(ui.selected==9){prefs.putBool("dex",!prefs.getBool("dex",false));loadPokedex();ui.dexIndex=0;}break;
 case Page::Translation:if(ui.selected<(int)ui.translations.size())setTranslation(ui.translations[ui.selected].code);ui.page=translationFrom;ui.selected=translationFromSel;break;
 case Page::Wifi:if(!ui.ap)startAP();break;
 case Page::Launcher:
  if(ui.selected==LAUNCH_WIFI){wifiFromLauncher=true;startAP();}
  else if(ui.selected==LAUNCH_WEATHER){ui.page=Page::Weather;if(!ui.weather.valid)nextWeather=0;}
  else if(ui.selected==LAUNCH_BIBLE)openDevotionalPage(); // the Bible row opens today's devotional; BIBLE on that page opens the reader home
  else if(ui.selected==LAUNCH_GEAR){ui.page=Page::Settings;ui.selected=0;}
  else if(ui.selected==LAUNCH_POKEDEX){ui.page=Page::Pokedex;ui.selected=std::min(ui.dexIndex,std::max(0,(int)ui.dex.size()-1));}
  else{ui.tab=ui.selected-LAUNCH_TAB0;ui.listPage=0;goHome();if(ui.tab==0){if(!ui.recent.empty())ui.selected=HOME_ALL_ROW;}else ui.selected=HOME_NEXT;} // straight into the list
  break;
 case Page::BibleHome:if(ui.selected==1)openBible(BibleRef{});else if(ui.selected==0)openDevotionalPage();else if(ui.selected==2){ui.bible.pick=ui.bible.book-1;ui.page=Page::BibleBooks;ui.selected=0;}
  else if(ui.selected==3){ui.page=Page::Characters;ui.selected=std::min(ui.characterIndex,std::max(0,(int)ui.characters.size()-1));}
  else if(ui.selected==4){translationFrom=Page::BibleHome;translationFromSel=4;ui.page=Page::Translation;ui.selected=0;for(size_t i=0;i<ui.translations.size();i++)if(ui.translations[i].code==bibleCode.c_str())ui.selected=i;}
  else{loadSample();ui.page=Page::TextSize;ui.selected=ui.textSize;}break;
 case Page::Characters:if(!ui.characters.empty()){ui.characterIndex=ui.selected;openCharacter();}break;
 case Page::Pokedex:if(!ui.dex.empty())openPokemon(ui.selected,false);break; // opening a card is silent: HEAR on the card plays the cry and reads the entry
 case Page::Pokemon:if(ui.dexCard.valid()&&!audio::playing()){pendingCry=ui.dexCard.n;pendingCrySay=dexSpeech(ui.dexCard);}break; // the cry, then the entry read aloud
 case Page::Character:if(!ui.card.passages.empty()){BibleRef r=parseBibleRef(ui.card.passages[0]);if(r.valid())openBible(r);}break;
 case Page::TextSize:ui.page=Page::BibleHome;ui.selected=5;break;
 case Page::Devotional:{const int btn=ui.selected-devotionalLayout(ui).scrolls; // below the buttons while scrolling: a press scrolls on
  if(btn<0){ui.selected++;}
  else if(btn==0&&speakState){stopSpeaking();} // reading: a press stops it
  else if(btn==0){if(ui.devotional.valid&&!voiceKey.isEmpty()&&!audio::playing()){static VoiceJob job;memset(&job,0,sizeof(job));snprintf(job.say,sizeof(job.say),"%s",devotionalSpeech(ui.devotional).c_str());snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());if(xQueueSend(voiceQueue,&job,0)==pdTRUE)Serial.println("DEVOTIONAL reading aloud");}}
  else if(btn==1){stopSpeaking();ui.page=Page::BibleHome;ui.selected=0;}
  else{stopSpeaking();goLauncher(LAUNCH_BIBLE);}
  break;}
 case Page::Bible:
  if(speakState&&readingVerse>0){const uint32_t at=readingAt;pausedAt={(int)(at>>16),(int)((at>>8)&255),(int)readingVerse};pausedTo=readingTo;stopSpeaking();ui.readPaused=true;Serial.printf("READ paused at %s\n",bibleRefLabel(pausedAt).c_str());}
  else if(ui.readPaused){ui.readPaused=false;static VoiceJob job;memset(&job,0,sizeof(job));job.readBook=pausedAt.book;job.readChapter=pausedAt.chapter;job.readFrom=pausedAt.verse;job.readTo=pausedTo;
   snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());if(xQueueSend(voiceQueue,&job,0)==pdTRUE)Serial.printf("READ resumed at %s\n",bibleRefLabel(pausedAt).c_str());}
  else{ui.bible.pick=ui.bible.book-1;ui.bible.pickBook=ui.bible.book;ui.page=Page::BibleBooks;}
  break;
 case Page::BibleBooks:ui.bible.pickBook=ui.bible.pick+1;ui.bible.pick=ui.bible.pickBook==ui.bible.book?ui.bible.chapter-1:0;ui.page=Page::BibleChapters;break;
 case Page::BibleChapters:{BibleRef r;r.book=ui.bible.pickBook;r.chapter=ui.bible.pick+1;openBible(r);break;}
 default:break;
 }dirty=true;
}
static void handleResults(){
 FetchResult* r=nullptr;if(xQueueReceive(resultQueue,&r,0)!=pdTRUE)return;requestBusy=false;
 if(r->isVoice){
  if(r->voiceInterim){if(ui.page==Page::Voice&&ui.voice==VoiceState::Thinking){ui.voiceNote="LOOKING THAT UP...";dirty=true;}delete r;return;}
  if(ui.page==Page::Voice&&ui.voice==VoiceState::Thinking){
   const VoiceReply& v=r->voice;
   if(!v.ok){ui.voice=VoiceState::Error;ui.voiceNote=v.error;}
   else if(v.action==VoiceAction::Answer||v.action==VoiceAction::Fact){ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceAnswer=v.answer;ui.voiceLeague=v.league;ui.voiceTeamId=v.teamId;ui.voiceTeamName=v.teamName;}
   else if(v.action==VoiceAction::Follow||v.action==VoiceAction::Unfollow){ // the MINE tab follows the list, so rebuild whichever list is up
    const bool changed=v.action==VoiceAction::Follow?followTeam(v.league,v.teamId,v.teamName):unfollowTeam(v.league,v.teamId);
    ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceAnswer=v.answer;ui.voiceLeague=v.league;ui.voiceTeamId=v.teamId;ui.voiceTeamName=v.teamName;
    if(ui.returnPage==Page::Launcher)buildLauncher();else if(ui.returnPage==Page::Home)buildRecent();
    Serial.printf("VOICE %s %s (%s) changed=%d following=%u\n",v.action==VoiceAction::Follow?"follow":"unfollow",v.teamName.c_str(),v.teamId.c_str(),(int)changed,(unsigned)ui.favorites.size());}
   else if(v.action==VoiceAction::OpenDevotional){ui.voice=VoiceState::Idle;openDevotionalPage();Serial.println("VOICE opened devotional");}
   else if(v.action==VoiceAction::OpenPokemon){
    const int i=v.name.empty()?-2:findPokemon(ui.dex,v.name);
    if(ui.dex.empty()){ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceAnswer=ui.dexOnBoard?"The Pokedex is off. Turn it on in Settings.":"The Pokedex isn't loaded on this board yet.";}
    else if(i==-2){ui.voice=VoiceState::Idle;ui.page=Page::Pokedex;ui.selected=std::min(ui.dexIndex,(int)ui.dex.size()-1);Serial.println("VOICE opened pokedex");}
    else if(i<0){ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceAnswer="My Pokedex only has the first 151 Pokemon, Bulbasaur to Mew.";}
    else{ui.voice=VoiceState::Idle;openPokemon(i,true,"");pendingCrySay=v.answer.empty()?dexSpeech(ui.dexCard):v.answer;Serial.printf("VOICE opened pokemon %s\n",ui.dex[i].name.c_str());}}
   else if(v.action==VoiceAction::OpenCharacter){if(openCharacterNamed(v.name)){ui.voice=VoiceState::Idle;Serial.printf("VOICE opened character %s\n",v.name.c_str());}else{ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceAnswer="I don't have a card for "+v.name+" yet.";}}
   else if((v.action==VoiceAction::OpenSchedule||v.action==VoiceAction::OpenLeague)&&!inSeason(v.league,time(nullptr))){ // MLB and college basketball share a tab; the one out of season has no scoreboard
    ui.voice=VoiceState::Answer;ui.voiceHeard=v.heard;ui.voiceLeague=-1;ui.voiceTeamId.clear();
    ui.voiceAnswer=v.league==0?"Baseball is between seasons. Its tab shows college basketball until April.":"College basketball is between seasons. Its tab shows baseball until November.";}
   else if(v.action==VoiceAction::OpenSchedule){ui.voice=VoiceState::Idle;ui.tab=leagueTab(v.league);loadLeagueTab();ui.page=Page::Schedule;ui.listPage=0;ui.selected=0;nextFetch=0;Serial.printf("VOICE opened schedule league=%d\n",v.league);}
   else if(v.action==VoiceAction::OpenWeather){ui.voice=VoiceState::Idle;ui.page=Page::Weather;ui.selected=0;if(!ui.weather.valid)nextWeather=0;Serial.println("VOICE opened weather");}
   else if(v.action==VoiceAction::OpenBible){ui.voice=VoiceState::Idle;ui.readPaused=false;openBible(v.daily?ui.votd:v.bible);Serial.printf("VOICE opened bible %s\n",bibleRefLabel(v.daily?ui.votd:v.bible).c_str());}
   else{ // go straight to the page that shows what was asked for
    ui.voice=VoiceState::Idle;ui.league=v.league;ui.filter.clear();ui.date=ui.clockValid?localDate(time(nullptr)):ui.date;ui.feed=true;followToday=true;
    if(v.action==VoiceAction::OpenStandings){ui.origin={Page::Home,ui.league,ui.date,"",true};openStandings(v.league,v.teamId,v.group,v.scope,false);}
    else if(v.action==VoiceAction::OpenTeam){Team t;t.id=v.teamId;t.name=v.teamName;openTeam(t,Page::Home,"");}
    else if(v.action==VoiceAction::OpenLeague){ui.tab=leagueTab(v.league);ui.listPage=0;goHome();}
    else{ui.page=Page::Games;loadView();
     if(v.action==VoiceAction::OpenGame){auto it=std::find_if(ui.snapshot.games.begin(),ui.snapshot.games.end(),[&](const Game& g){return g.id==v.gameId;});
      if(it!=ui.snapshot.games.end()){ui.gameIndex=it-ui.snapshot.games.begin();ui.page=Page::Detail;ui.selected=0;}}
    }
    Serial.printf("VOICE opened action=%d league=%d team=%s game=%s\n",(int)v.action,v.league,v.teamId.c_str(),v.gameId.c_str());
   }
   dirty=true;
  }
  delete r;return;
 }
 if(r->isDevoSync){
  Serial.printf("FETCH devosync ok=%d fetched=%d http=%d\n",r->ok,r->fetched,r->code);
  if(r->ok){prefs.putLong64("devosync",time(nullptr));refreshDevoHash();if(devotionalStale())nextDevotional=0;if(r->fetched>=40)nextDevoSync=millis()+5000;} // more to do: go again shortly
  if(devoSyncPending){devoSyncPending=false;if(refreshWake)refreshPending--;}
  delete r;return;
 }
 if(r->isDevotional){
  ui.devotionalLoading=false;Serial.printf("FETCH devotional ok=%d http=%d title=%s\n",r->ok,r->code,r->devotional.title.c_str());
  if(r->ok){ui.devotional=r->devotional;prefs.putString("devo",encodeDevotional(ui.devotional).c_str());ui.dayScene=Scene{};if(ui.page==Page::Devotional)loadDayScene();
   if(ui.devotional.fromFile&&ui.devotional.ref.valid()){ui.votd=ui.devotional.ref;ui.votdText=ui.devotional.verse;if(ui.page==Page::Launcher){buildLauncher();}dirty=true;}} // the file's verse is the day's verse
  if(devotionalPending){devotionalPending=false;if(refreshWake)refreshPending--;}
  if(ui.page==Page::Devotional||ui.page==Page::BibleHome)dirty=true;delete r;return;
 }
 if(r->isUpdate){
  updateBusy=false;autoUpdateCheck=false;Serial.printf("FETCH update ok=%d installed=%d note=%s\n",r->ok,r->installed,r->note.c_str());
  if(r->installed){ui.page=Page::Update;ui.updateNote=r->note;restartAt=millis()+3000;}
  else if(ui.page==Page::Update)ui.updateNote=r->ok?"UP TO DATE - V" FIRMWARE_VERSION " IS THE LATEST":"COULD NOT UPDATE: "+r->note;
  if(refreshWake)refreshPending--;dirty=true;delete r;return;
 }
 if(r->isWeather){
  Serial.printf("FETCH weather ok=%d http=%d temp=%d hi=%d lo=%d rain=%d code=%d city=%s\n",r->ok,r->code,r->weather.temp,r->weather.high,r->weather.low,r->weather.rain,r->weather.code,r->weather.city.c_str());
  if(r->ok){ui.weather=r->weather;prefs.putString("weather",encodeWeatherCache(ui.weather).c_str());nextWeather=millis()+3600000;}else nextWeather=millis()+300000;
  if(refreshWake)refreshPending--;if(ui.page==Page::Launcher||ui.page==Page::Weather)dirty=true;delete r;return;
 }
 if(r->isStandings){
  ui.standingsLoading=false;Serial.printf("FETCH standings league=%d ok=%d groups=%u\n",r->league,r->ok,(unsigned)r->standings.groups.size());
  if(r->ok&&r->league==standingsLeagueWanted&&r->standings.scope==standingsScopeWanted){ui.standings=r->standings;if(ui.page==Page::Standings)aimStandings();dirty=true;}
  delete r;return;
 }
 if(r->isDetail){
  Serial.printf("FETCH detail game=%s http=%d ok=%d\n",r->game.c_str(),r->code,r->ok);
  if(ui.page==Page::Detail&&ui.gameIndex<(int)ui.snapshot.games.size()&&ui.snapshot.games[ui.gameIndex].id==r->game){ui.detail=r->ok?r->detail:GameDetail{};ui.detail.id=r->game;dirty=true;}
  detailFetchedAt=millis();delete r;return;
 }
 connFails=r->ok?0:(r->code<=0&&!voiceHolding()?connFails+1:connFails);
 Serial.printf("FETCH league=%d date=%s feed=%d team=%s http=%d ok=%d games=%u more=%d\n",r->league,r->date.c_str(),r->feed,r->team.c_str(),r->code,r->ok,(unsigned)r->snapshot.games.size(),r->more);
 if(r->ok){ui.storage=r->stored;if(lastDateSaved!=r->date.c_str()){lastDateSaved=r->date.c_str();prefs.putString("lastDate",lastDateSaved);}
  if(r->feed&&ui.page==Page::Home&&(ui.tab==0||r->league==ui.league)){const int keep=ui.selected;buildRecent();ui.selected=std::min(keep,ui.tab>0?HOME_NEXT+(int)visibleGames(ui).size():HOME_ALL_ROW-1+(int)ui.recent.size());dirty=true;}
  if(r->feed&&ui.page==Page::Launcher){buildLauncher();dirty=true;}
  if(r->feed&&ui.page==Page::Schedule&&r->league==ui.league){loadLeagueTab();dirty=true;}
  if(r->feed&&r->team.empty()){leagueLive[r->league]=leagueActive(r->snapshot,time(nullptr));leagueFetched[r->league]=millis();leagueMore[r->league]=r->more;}
  if(r->feed&&refreshWake&&!r->more)refreshPending--;}
 if(sameView(r->league,r->date,r->feed,r->team)){
  ui.fetching=false;ui.failed=!r->ok;
  if(r->ok){
   std::string id=ui.gameIndex<(int)ui.snapshot.games.size()?ui.snapshot.games[ui.gameIndex].id:"";
   ui.snapshot=std::move(r->snapshot);
   if(ui.page==Page::Detail){auto it=std::find_if(ui.snapshot.games.begin(),ui.snapshot.games.end(),[&](const Game& g){return g.id==id;});if(it==ui.snapshot.games.end()){ui.page=Page::Games;ui.selected=0;}else ui.gameIndex=it-ui.snapshot.games.begin();}
   if(ui.page==Page::Games){ui.selected=std::min(ui.selected,(int)visibleGames(ui).size());if(ui.selected==0&&(ui.feed||!ui.filter.empty())&&!ui.snapshot.games.empty())ui.selected=1;}
  }dirty=true;
 }
 // A feed with days still to backfill continues almost immediately.
 const bool other=!sameView(r->league,r->date,r->feed,r->team)&&(ui.page==Page::Games||ui.page==Page::Detail||(viewPage()&&!refreshWake&&leagueWanted(ui.league,millis()))); // the page moved on meanwhile: its league next
 const bool pending=(!viewPage()||refreshWake)&&nextLeague(millis())>=0; // another league is stale or still unfetched since the wake
 fetchFails=r->ok?0:voiceHolding()?fetchFails:fetchFails+1; // a first miss is usually Wi-Fi still settling after a wake: soon again, then every two minutes
 nextFetch=other?0:millis()+(r->ok?(r->more||pending?1500:60000):fetchFails<=3?5000:120000);delete r;
}
static void serialControl(){
 // Local USB diagnostic commands. No credentials or private state are logged.
 if(!Serial.available())return;char ch=Serial.read();
 if(ch=='u'||ch=='d'||ch=='s'||ch=='b'){Key k{ch=='u'?0:ch=='d'?1:ch=='s'?2:3,ButtonEvent::Click};keyAction(k);lastKeyAt=millis();}
 if(ch=='h')keyAction({2,ButtonEvent::Hold});if(ch=='r')keyAction({2,ButtonEvent::ReleaseHold});
 if(ch=='p'){Serial.println("FRAME_BEGIN");for(int i=0;i<48000;i++){Serial.printf("%02x",canvas.getBuffer()[i]);if(i%100==99)Serial.println();}Serial.println("FRAME_END");}
 if(ch=='w')startAP();
 if(ch=='c'){chime();Serial.println("CHIME");}
 if(ch=='E'){File f=LittleFS.open("/power.log",FILE_READ);Serial.println("POWER_BEGIN");if(f){while(f.available())Serial.write(f.read());f.close();}Serial.println("POWER_END");}
 if(ch=='N'){upcomingForce=ALL_LEAGUES;nextFetch=0;for(int l=0;l<LEAGUES;l++)leagueFetched[l]=0;Serial.println("REFRESH scores and schedule");}
 if(ch=='Z'){int mask=0;const int64_t planned=planRefresh(mask);Serial.printf("WAKE in %lld s (%.1f h) battery=%d%% idle=%lus refreshWake=%d nextRefresh=%llds leagues=0x%x live=%d%d%d%d\n",(long long)secondsUntilWake(),secondsUntilWake()/3600.0,batteryPercent(),(unsigned long)((millis()-lastKeyAt)/1000),refreshWake,(long long)planned,mask,leagueLive[0],leagueLive[1],leagueLive[2],leagueLive[3]);}
 if(ch=='I'){Serial.println("SLEEP idle (forced)");lastKeyAt=0;idleSleep();}
 if(ch=='L'){String v=Serial.readStringUntil('\n');v.trim();setLocation(v);}
 if(ch=='F'){ // storage map: data partition usage by folder, plus NVS and app slot facts
  Serial.printf("FS total=%u used=%u free=%u\n",(unsigned)LittleFS.totalBytes(),(unsigned)LittleFS.usedBytes(),(unsigned)(LittleFS.totalBytes()-LittleFS.usedBytes()));
  std::function<void(const char*,size_t&,int&,int)> walk=[&](const char* path,size_t& bytes,int& files,int depth){File d=LittleFS.open(path);if(!d||!d.isDirectory())return;File e=d.openNextFile();while(e){if(e.isDirectory()){if(depth<3){std::string sub=std::string(path)+(path[strlen(path)-1]=='/'?"":"/")+e.name();walk(sub.c_str(),bytes,files,depth+1);}}else{bytes+=e.size();files++;}e=d.openNextFile();}};
  File root=LittleFS.open("/");File e=root.openNextFile();size_t loose=0;int looseN=0;
  while(e){if(e.isDirectory()){size_t b=0;int n=0;std::string p=std::string("/")+e.name();walk(p.c_str(),b,n,1);Serial.printf("FS dir %-10s files=%d bytes=%u\n",e.name(),n,(unsigned)b);}else{loose+=e.size();looseN++;Serial.printf("FS file %-14s %u\n",e.name(),(unsigned)e.size());}e=root.openNextFile();}
  Serial.printf("FS loose files=%d bytes=%u\n",looseN,(unsigned)loose);
  nvs_stats_t st;if(nvs_get_stats(NULL,&st)==ESP_OK)Serial.printf("NVS used=%u free=%u entries total=%u\n",(unsigned)st.used_entries,(unsigned)st.free_entries,(unsigned)st.total_entries);
  const esp_partition_t* run=esp_ota_get_running_partition();Serial.printf("APP running=%s size=%u\n",run?run->label:"?",run?(unsigned)run->size:0);
 }
 if(ch=='P'){ // PMU rail dump: DCDC enables 0x80, LDO enables 0x90/0x91, LDO voltages 0x92-0x9B, status 0x00/0x01, battery 0xA4
  Serial.print("PMU");for(uint8_t reg:{0x00,0x01,0x80,0x82,0x83,0x84,0x85,0x86,0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0x9b,0xa4})Serial.printf(" %02x=%02x",reg,pmuRead(reg));Serial.println();
 }
 if(ch=='D'){ui.devotional=Devotional{};nextDevotional=0;Serial.println("DEVOTIONAL requested");}
 if(ch=='Y'){prefs.putLong64("devosync",0);nextDevoSync=0;Serial.println("DEVOSYNC requested");}
 if(ch=='U'){requestUpdate(true);Serial.println("UPDATE check requested");}
 if(ch=='W'){nextWeather=0;Serial.printf("WEATHER requested (cached: %s)\n",weatherSpeech(ui.weather).c_str());}
 if(ch=='Q'){String v=Serial.readStringUntil('\n');v.trim();const int i=findPokemon(ui.dex,v.c_str());if(i>=0){openPokemon(i,true);pendingCrySay=dexSpeech(ui.dexCard);}lastKeyAt=millis();Serial.printf("POKEMON %s %s art=%dx%d\n",i>=0?"open":"unknown",v.c_str(),ui.dexArt.w,ui.dexArt.h);return;}
 if(ch=='C'){String v=Serial.readStringUntil('\n');v.trim();const bool ok=openCharacterNamed(v.c_str());lastKeyAt=millis();dirty=true;Serial.printf("CHARACTER %s %s scene=%s %dx%d\n",ok?"open":"unknown",v.c_str(),ui.scene.id.c_str(),ui.scene.w,ui.scene.h);return;}
 if(ch=='J'){openDevotionalPage();lastKeyAt=millis();dirty=true;Serial.printf("DEVOTIONAL page scene=%s %dx%d\n",ui.dayScene.id.c_str(),ui.dayScene.w,ui.dayScene.h);return;}
 if(ch=='z'){keyAction({3,ButtonEvent::Hold});keyAction({3,ButtonEvent::ReleaseHold});} // a BOOT hold: sleep now
 if(ch=='X'){Serial.println("SELF-HEAL test restart");Serial.flush();rtcTab=ui.tab;rtcSelfHeal=1;delay(200);ESP.restart();} // exercise the self-heal path
 if(ch=='G'){loadDayScene();ui.now=time(nullptr);renderer.sleepVerse(ui);applyTheme(canvas.getBuffer());EPD_3IN97_WaitIdle();EPD_3IN97_Display_Partial(canvas.getBuffer(),shown);if(shown)memcpy(shown,canvas.getBuffer(),48000);lastKeyAt=millis();Serial.printf("SLEEP preview scene=%s %dx%d: %s\n",ui.dayScene.id.c_str(),ui.dayScene.w,ui.dayScene.h,ui.dayScene.caption.c_str());return;} // the sleep screen's body, without sleeping; the next button redraws the page
 if(ch=='B'){String v=Serial.readStringUntil('\n');v.trim();BibleRef r=v.equalsIgnoreCase("daily")?ui.votd:parseBibleRef(v.c_str());openBible(r);lastKeyAt=millis();Serial.printf("BIBLE open %s page=%d/%u votd=%s\n",bibleRefLabel(r).c_str(),ui.bible.page+1,(unsigned)ui.bible.pages.size(),bibleRefLabel(ui.votd).c_str());}
 if(ch=='K'){String value=Serial.readStringUntil('\n');value.trim();voiceKey=value;prefs.putString("orkey",voiceKey);Serial.printf("VOICE key %s (%u chars)\n",voiceKey.isEmpty()?"cleared":"saved",(unsigned)voiceKey.length());}
 if(ch=='S'){String text=Serial.readStringUntil('\n');text.trim();static VoiceJob job;memset(&job,0,sizeof(job));snprintf(job.say,sizeof(job.say),"%s",text.c_str());snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());if(xQueueSend(voiceQueue,&job,0)==pdTRUE)Serial.println("VOICE speaking test text");}
 if(ch=='R'){int from=Serial.parseInt();static VoiceJob job;memset(&job,0,sizeof(job));job.readBook=ui.bible.book;job.readChapter=ui.bible.chapter;job.readFrom=std::max(1,from);job.readTo=255; // read the open chapter aloud from a verse (testing)
  snprintf(job.key,sizeof(job.key),"%s",voiceKey.c_str());snprintf(job.voice,sizeof(job.voice),"%s",ttsVoice.c_str());ui.readPaused=false;Serial.printf("READ requested %s from %d queued=%d\n",bibleRefLabel({ui.bible.book,ui.bible.chapter,0}).c_str(),job.readFrom,xQueueSend(voiceQueue,&job,0)==pdTRUE);}
 if(ch=='a'){keyAction({2,ButtonEvent::Hold});voiceDemoRelease=millis()+4000;Serial.println("VOICE demo: listening for 4 s");}
 if(ch=='v'){ // microphone check: 3 s of PCM as hex
  if(audio::startRecording()){delay(3000);uint8_t* pcm=nullptr;size_t n=audio::stopRecording(&pcm);
   Serial.printf("PCM_BEGIN %u\n",(unsigned)n);for(size_t i=0;i<n;i++){Serial.printf("%02x",pcm[i]);if(i%128==127)Serial.println();}Serial.println("\nPCM_END");heap_caps_free(pcm);
  }else Serial.println("PCM_FAIL");
 }
 if(ch=='T'){
  String value=Serial.readStringUntil('\n');int64_t epoch=strtoll(value.c_str(),nullptr,10);
  if(epoch>=1700000000LL&&epoch<4102444800LL){timeval tv{(time_t)epoch,0};settimeofday(&tv,nullptr);ui.clockValid=true;writeRtc();nextFetch=0;dirty=true;Serial.println("CLOCK set from USB host");}
 }
 if(ch=='?')Serial.printf("STATUS page=%d sel=%d tab=%d league=%d feed=%d team=%s conf=%s standings=%d/%s games=%u covered=%u wifi=%d clock=%d heap=%u largest=%u psram=%u saved=%lld uptime=%lu epoch=%lld reason=%d\n",(int)ui.page,ui.selected,ui.tab,ui.league,ui.feed,ui.filter.c_str(),teamConference(ui.filter).c_str(),ui.standings.league,ui.standings.scope.c_str(),(unsigned)ui.snapshot.games.size(),(unsigned)ui.snapshot.covered.size(),ui.online,ui.clockValid,ESP.getFreeHeap(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),ESP.getFreePsram(),ui.snapshot.updated,(unsigned long)millis(),(long long)time(nullptr),disconnectReason.load());
 if(ch=='?')Serial.printf("LOCAL IP %s\n",WiFi.localIP().toString().c_str());
 if(ch=='?')Serial.printf("VOICE state=%d key=%u codec=%d recording=%d playing=%d speak=%d\n",(int)ui.voice,(unsigned)voiceKey.length(),audio::available(),audio::recording(),audio::playing(),speakReplies);
 if(ch=='?')Serial.printf("PANEL partials=%d pending=%d busy=%d idleMs=%lu sinceFull=%lu keysQueued=%u\n",partialCount,panelPending,EPD_3IN97_Busy(),(unsigned long)(millis()-lastKeyAt),(unsigned long)(millis()-lastFullRefresh),(unsigned)uxQueueMessagesWaiting(inputQueue));
}
void setupApp(){
 Serial.begin(115200);Serial.setTimeout(1000);delay(500);Serial.println("POCKLE v" FIRMWARE_VERSION " boot");ui.version=FIRMWARE_VERSION;
 prefs.begin("pixel-league",false) /* NVS namespace kept from the old name so existing devices keep their settings */;ssid=prefs.getString("ssid","");password=prefs.getString("pass","");tz=prefs.getString("tz",zones[0]);setenv("TZ",tz.c_str(),1);tzset();lastDateSaved=prefs.getString("lastDate","");voiceKey=prefs.getString("orkey","");ttsVoice=prefs.getString("voice","alloy");ui.ttsVoice=ttsVoice.c_str();speakReplies=prefs.getBool("speak",true);darkMode=prefs.getBool("dark",false);ui.dark=darkMode;nightSleep=prefs.getBool("night",true);ui.nightSleep=nightSleep;
 Wire.begin(41,42);powerUpFromSleep();panelPower(true);ui.clockValid=readRtc();audio::init();
 ui.speak=speakReplies;fsOK=LittleFS.begin(false);
 // This dedicated new filesystem partition is initialized only on first app boot.
 if(!fsOK&&!prefs.getBool("fsInit",false)){fsOK=LittleFS.format()&&LittleFS.begin(false);}
 if(fsOK)prefs.putBool("fsInit",true);ui.storage=fsOK;loadFavorites();
 ui.textSize=std::max(0,std::min(2,(int)prefs.getInt("textsz",1))); // before the chapter is laid out
 {const uint32_t pos=prefs.getUInt("bible",0);BibleRef r;r.book=(pos>>16)&255;r.chapter=(pos>>8)&255;if(r.valid()){loadBibleChapter(r.book,r.chapter);ui.bible.page=std::min((int)(pos&255),std::max(0,(int)ui.bible.pages.size()-1));}else loadBibleChapter(43,1);}
 loadVerseOfDay();
 {Devotional d;if(decodeDevotional(prefs.getString("devo","").c_str(),d))ui.devotional=d;}
 bibleCode=prefs.getString("bibletr","bsb");loadTranslations();loadCharacters();loadPokedex();refreshDevotionalVerse();
 loadVerseOfDay(); // again, now that the cached devotional can name the verse
 {Weather w;if(decodeWeatherCache(prefs.getString("weather","").c_str(),w))ui.weather=w;nextWeather=(w.valid&&time(nullptr)-w.fetched<=3000)?1:0;} // a fresh cache waits until it is stale; 0 forces a fetch
 ui.date=ui.clockValid?localDate(time(nullptr)):prefs.getString("lastDate","").c_str();
 inputQueue=xQueueCreate(12,sizeof(Key));requestQueue=xQueueCreate(1,sizeof(FetchRequest));resultQueue=xQueueCreate(2,sizeof(FetchResult*));voiceQueue=xQueueCreate(2,sizeof(VoiceJob));
 xTaskCreatePinnedToCore(inputTask,"keys",3072,nullptr,2,nullptr,1);
 xTaskCreatePinnedToCore(networkTask,"scores",16384,nullptr,1,nullptr,0);
 xTaskCreatePinnedToCore(voiceTask,"voice",16384,nullptr,1,nullptr,0);

 WiFi.onEvent([](WiFiEvent_t event,WiFiEventInfo_t info){if(event==ARDUINO_EVENT_WIFI_STA_DISCONNECTED)disconnectReason=info.wifi_sta_disconnected.reason;
  else if(event==ARDUINO_EVENT_WIFI_AP_STACONNECTED){Serial.println("AP phone joined");apPollNow=true;}else if(event==ARDUINO_EVENT_WIFI_AP_STADISCONNECTED)Serial.println("AP phone left");
  else if(event==ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED)Serial.printf("AP phone got ip %s\n",IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());}); // the setup log shows how far a phone gets
 WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(true);if(ssid.length()){WiFi.begin(ssid.c_str(),password.c_str());nextReconnect=millis()+45000;}
 DEV_Module_Init();EPD_3IN97_Init();
 if(ssid.isEmpty())startAP();
 shown=(uint8_t*)malloc(48000);ui.page=Page::Launcher;ui.wifiPrompt=ssid.isEmpty();ui.selected=ui.wifiPrompt?LAUNCH_WIFI:LAUNCH_TAB0+ui.tab;buildLauncher(); // a board with no network opens on the Wi-Fi button
 {tm lt{};time_t now=time(nullptr);localtime_r(&now,&lt);if(lt.tm_hour==23&&lt.tm_min==0)lastSleepDay=lt.tm_yday;
  const auto cause=esp_sleep_get_wakeup_cause();refreshWake=cause==ESP_SLEEP_WAKEUP_TIMER;refreshStarted=millis();
  if(cause==ESP_SLEEP_WAKEUP_TIMER||cause==ESP_SLEEP_WAKEUP_EXT1||rtcSelfHeal){ui.tab=rtcTab;if(ui.tab<0||ui.tab>=HOME_TABS)ui.tab=0;}
  if(rtcSelfHeal){Serial.printf("SELF-HEAL restarted, back on tab %d\n",ui.tab);rtcSelfHeal=0;}
  refreshMaskBits=ALL_LEAGUES;refreshPending=0;for(int l=0;l<LEAGUES;l++)if(inSeason(l,time(nullptr)))refreshPending++; // the morning wake (or a button) refreshes every league
  if(ui.clockValid){Snapshot f;const std::string today=localDate(time(nullptr));for(int l=0;l<LEAGUES;l++)leagueLive[l]=loadCache(l,today,true,"",f)&&leagueActive(f,time(nullptr));} // live leagues (from the caches) are fetched first after a wake
  if(refreshWake&&(!ui.weather.valid||time(nullptr)-ui.weather.fetched>3000))refreshPending++; // only leagues with a game on (or a stale cache), plus the weather when stale
  {tm lt{};time_t t=time(nullptr);localtime_r(&t,&lt);autoUpdateCheck=refreshWake&&ui.clockValid&&lt.tm_hour==6;if(autoUpdateCheck)refreshPending++;}
  refreshDevoHash();if(refreshWake&&ui.clockValid&&devoSyncDue()){devoSyncPending=true;refreshPending++;} // the library sync rides on a wake every six hours
  if(refreshWake&&ui.clockValid&&ui.votd.valid()&&devotionalStale()){devotionalPending=true;refreshPending++;} // a new day's devotional rides on the wake // the 6:30 wake also looks for a new release
  {char ev[40];snprintf(ev,sizeof(ev),"boot cause=%d refresh=%d",(int)cause,refreshWake);powerLog(ev);}
  Serial.printf("WAKE cause=%d refresh=%d leagues=0x%x pending=%d tab=%d sleeps=%d battery=%d%%\n",(int)cause,refreshWake,refreshMaskBits,refreshPending,ui.tab,rtcSleeps,batteryPercent());}
 ui.now=time(nullptr);renderer.render(ui);applyTheme(canvas.getBuffer());EPD_3IN97_Display_Base(canvas.getBuffer());dirty=false;
 if(shown)memcpy(shown,canvas.getBuffer(),48000);lastFullRefresh=millis();
 Serial.println("READY: rocker browse/select, BOOT back, hold rocker voice status");
}
void loopApp(){
 uint32_t now=millis();
 if(pendingCry)queuePendingCry();
 if(beginAt&&(int32_t)(now-beginAt)>=0){beginAt=0;WiFi.disconnect(false,false);WiFi.begin(ssid.c_str(),password.c_str());}
 bool connected=WiFi.status()==WL_CONNECTED;
 if(connectionPending&&!beginAt&&connected){connectionPending=false;connectionFailed=false;connectedAt=now;}
 if(connectionPending&&now-connectionStarted>=35000){connectionPending=false;connectionFailed=true;ui.notice="Could not connect. Check Wi-Fi details on phone.";dirty=true;}

 if(connected!=ui.online){ui.online=connected;dirty=true;nextFetch=0;if(connected){connectedAt=now;connectionFailed=false;reconnectDelay=5000;if(!sntpStarted){
 esp_sntp_config_t cfg=ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");cfg.wait_for_sync=false;cfg.sync_cb=[](struct timeval*){timeSynced=true;};
 sntpStarted=esp_netif_sntp_init(&cfg)==ESP_OK;
 }ui.notice="Connected!";}else{ui.notice="Connection lost. Saved scores remain available.";nextReconnect=now+5000;offlineAt=now;ui.offlineSince=ui.clockValid?time(nullptr):0;}}
 {const bool prompt=!connected&&(ssid.isEmpty()||now-offlineAt>=WIFI_PROMPT_MS);
  if(prompt!=ui.wifiPrompt){ui.wifiPrompt=prompt;if(ui.page==Page::Launcher){if(!prompt&&ui.selected==LAUNCH_WIFI)ui.selected=LAUNCH_TAB0+ui.tab;buildLauncher();dirty=true;}}}
 if(!connected&&!connectionPending&&ssid.length()&&(int32_t)(now-nextReconnect)>=0){WiFi.reconnect();nextReconnect=now+reconnectDelay;reconnectDelay=std::min(uint32_t(60000),reconnectDelay*2);}
 if(timeSynced.exchange(false)){ui.clockValid=true;writeRtc();lastRtcWrite=now;nextFetch=0;dirty=true;}
 if(ui.clockValid&&now-lastRtcWrite>3600000){writeRtc();lastRtcWrite=now;}
 ui.now=time(nullptr);
 if(ui.clockValid&&followToday&&ui.date!=localDate(ui.now)&&ui.page!=Page::Date&&ui.page!=Page::Detail){ui.date=localDate(ui.now);loadView();}
 {const int s=speakState;if(s!=ui.speaking){ui.speaking=s;if(ui.page==Page::Devotional||ui.page==Page::Bible)dirty=true;}}
 {const int v=readingVerse;static int shown=0;if(v!=shown){shown=v;const uint32_t at=readingAt; // the reader follows the verse being read
   if(v>0&&ui.page==Page::Bible&&ui.bible.book==(int)(at>>16)&&ui.bible.chapter==(int)((at>>8)&255)){ui.bible.verse=v;const int p=biblePageOf(ui.bible.pages,v);if(p!=ui.bible.page){ui.bible.page=p;saveBiblePos();}dirty=true;}}}
 {static int lastMinute=-1;tm lt{};localtime_r((const time_t*)&ui.now,&lt);if(ui.clockValid&&lt.tm_min!=lastMinute){lastMinute=lt.tm_min;if(ui.page==Page::Launcher)dirty=true;}} // the strip clock
 static uint32_t batteryRead=0;if(!batteryRead||now-batteryRead>60000){batteryRead=now;const int b=batteryPercent();if(b!=ui.battery){ui.battery=b;if(ui.page==Page::Launcher||ui.page==Page::Settings)dirty=true;}}
 static int votdDay=-1;if(ui.clockValid&&dayOfYear()!=votdDay){votdDay=dayOfYear();loadVerseOfDay();refreshDevoHash();nextDevotional=0;if(ui.page==Page::Launcher||ui.page==Page::BibleHome){if(ui.page==Page::Launcher)buildLauncher();dirty=true;}}
 if(ui.ap){dns.processNextRequest();server.handleClient();if(scanning){const int n=WiFi.scanComplete();if(n>=0)collectScan(n);if(n!=WIFI_SCAN_RUNNING)scanning=false;} // a board that was already online keeps the hotspot open so the user can change networks; one that joined through setup closes it two minutes later
  const bool joined=ui.online&&(int32_t)(connectedAt-apStarted)>=0;if(joined!=ui.joined){ui.joined=joined;dirty=true;if(joined&&ui.page==Page::Wifi)chime();}
  {static uint32_t polled=0;if((now-polled>500||apPollNow)&&!connectionPending){polled=now;apPollNow=false;const int n=WiFi.softAPgetStationNum();if(n!=ui.apClients){const bool first=ui.apClients==0&&n>0;ui.apClients=n;dirty=true;Serial.printf("AP phones=%d\n",n);if(first&&ui.page==Page::Wifi)chime();}}} // not while joining the home network: the hotspot may hop channels and drop the phone for a moment
  if(finishSetup&&(int32_t)(now-finishAt)>=0){stopAP();goLauncher();} // Finish on the phone: the board opens its home screen
  else if((ui.joined&&!connectionPending&&now-connectedAt>120000)||now-apStarted>600000)stopAP();}
 handleResults();serialControl();Key k;while(xQueueReceive(inputQueue,&k,0)==pdTRUE){keyAction(k);lastKeyAt=now;refreshWake=false;}
 if(voiceDemoRelease&&(int32_t)(now-voiceDemoRelease)>=0){voiceDemoRelease=0;keyAction({2,ButtonEvent::ReleaseHold});}
 standingsUpkeep();
 // Idle: after ten quiet minutes (or once a refresh wake has fetched its page) go back to sleep.
 // A freshly installed build proves itself once Wi-Fi and the clock are up (or after two minutes), else the bootloader rolls back on the next boot.
 static bool pendingVerify=true;if(pendingVerify&&((ui.online&&ui.clockValid)||now>120000)){pendingVerify=false;esp_ota_mark_app_valid_cancel_rollback();Serial.println("UPDATE build verified");}
 if(restartAt&&(int32_t)(now-restartAt)>=0&&!panelPending){Serial.println("UPDATE restarting");delay(100);ESP.restart();}
 if(autoUpdateCheck&&ui.online&&ui.clockValid&&!requestBusy)requestUpdate(false);
 const bool netFree=!requestBusy&&!voiceHolding();
 if(ui.online&&ui.clockValid&&netFree&&devoSyncDue()&&(int32_t)(now-nextDevoSync)>=0)requestDevoSync();
 if(ui.online&&ui.clockValid&&netFree&&devotionalStale()&&(int32_t)(now-nextDevotional)>=0)requestDevotional();
 // A screen left alone goes to sleep, the setup page included once its hotspot has closed, and a voice answer
 // or error still showing; only a hotspot that is open, a question in flight, sound, or an update keeps the board up.
 const bool voiceBusy=ui.voice!=VoiceState::Idle&&ui.voice!=VoiceState::Answer&&ui.voice!=VoiceState::Error;
 if(!ui.ap&&!voiceBusy&&!audio::playing()&&!audio::recording()&&!panelPending&&!updateBusy&&!restartAt&&!pendingVerify){
  const uint32_t quiet=now-std::max(lastKeyAt,(uint32_t)0);
  if(refreshWake&&((refreshPending<=0&&!requestBusy)||now-refreshStarted>60000))idleSleep();
  if(!refreshWake&&quiet>IDLE_MS&&now>IDLE_MS&&!requestBusy)idleSleep();
 }
 // The cap: nothing a kid can leave on the screen, and no request that never answered, keeps the board awake past an hour without a press.
 if(!updateBusy&&!restartAt&&!audio::recording()&&!ui.ap&&now-lastKeyAt>6*IDLE_MS&&now>6*IDLE_MS){Serial.println("SLEEP forced: an hour without a press");forcedSleep=true;idleSleep();}
 // Bedtime: at 11 pm local the board sleeps until 6:30 am (or a BOOT press). Only the
 // 11 pm transition triggers it, so waking it by hand at night keeps it awake.
 if(nightSleep&&ui.clockValid&&ui.page!=Page::Wifi&&!ui.ap){tm lt{};localtime_r((const time_t*)&ui.now,&lt);
  if(lt.tm_hour==23&&lt.tm_min==0&&lastSleepDay!=lt.tm_yday){lastSleepDay=lt.tm_yday;Serial.println("SLEEP scheduled bedtime");sleepScreen(true);}}
 // A matchup page fetches its details once, and again each minute while the game is on.
 if(ui.page==Page::Detail&&ui.online&&ui.clockValid&&netFree&&ui.gameIndex<(int)ui.snapshot.games.size()){
  const Game& g=ui.snapshot.games[ui.gameIndex];
  if(ui.detail.id!=g.id||(g.state!="post"&&now-detailFetchedAt>60000))requestDetail(g);
 }
 if(ui.online&&ui.clockValid&&netFree&&!requestBusy&&(int32_t)(now-nextWeather)>=0&&(!ui.weather.valid||ui.now-ui.weather.fetched>3000||nextWeather==0)){requestWeather();nextWeather=now+300000;}
 // The PWR key: the PMU latches a short press in IRQ status 2 (0x49, bit 3; write 1 to clear). A tap puts the board to sleep, like a BOOT hold.
 // (A long hold is the PMU's own power-off, after which a 1 s press powers the board back on.)
 {static uint32_t nextPmuPoll=0;if((int32_t)(now-nextPmuPoll)>=0){nextPmuPoll=now+200;const int st=pmuRead(0x49);
  if(st>0&&(st&0x0C)){pmuWrite(0x49,st&0x0C);Serial.printf("KEY pwr %s press\n",(st&0x08)?"short":"long");
   if((st&0x08)&&ui.page!=Page::Voice&&!ui.ap){stopSpeaking();idleSleep();return;}}}}
 // Self-heal: fetches that cannot even connect while the largest free internal block is under 48 KB mean TLS is starved of RAM
 // (fragmentation after a long session); a restart takes seconds, keeps every cache and setting, and returns to the same tab.
 if(connFails>=2&&!requestBusy&&!audio::playing()&&!ui.ap&&ui.voice==VoiceState::Idle){
  const size_t largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  if(largest<48*1024){Serial.printf("SELF-HEAL restart: %d fetches could not connect, heap=%u largest=%u\n",connFails,ESP.getFreeHeap(),(unsigned)largest);Serial.flush();rtcTab=ui.tab;rtcSelfHeal=1;delay(200);ESP.restart();}
  connFails=0; // RAM is fine: the failures were the network's, keep retrying normally
 }
 // Moving to a league not fetched since the wake (or gone stale) fetches it at once, not when the last page's minute is up.
 {static int lastTab=-1;if(ui.tab!=lastTab){lastTab=ui.tab;if(ui.tab>0&&viewPage()&&leagueWanted(ui.league,now))nextFetch=now;}}
 if(ui.online&&ui.clockValid&&netFree&&!requestBusy&&(int32_t)(now-nextFetch)>=0){
  if(viewPage()&&!refreshWake)requestScores(ui.league,ui.date,ui.feed,ui.filter);
  else { // background rotation: on a refresh wake only the planned leagues; awake, back to back until every league is fresh, then live leagues each minute and idle ones every 15
   const int l=nextLeague(now);
   if(l>=0){requestScores(l,localDate(ui.now),true);backgroundLeague=(l+1)%LEAGUES;}else nextFetch=now+60000;
  }
 }
 static bool wasFresh=false;bool isFresh=fresh(ui.snapshot,ui.now,ui.online,ui.failed);if(wasFresh!=isFresh){wasFresh=isFresh;if(ui.page==Page::Games||ui.page==Page::Detail)dirty=true;}
 // The panel refreshes in the background. Input keeps changing `ui` meanwhile
 // and is drawn as one frame the moment the panel is free, so the device never
 // stalls on a press. Ghost-cleaning full refreshes wait for an idle moment.
 if(panelPending&&!EPD_3IN97_Busy()){panelPending=false;Serial.printf("DRAW done ms=%lu\n",(unsigned long)(now-panelStartedAt));}
 if(panelPending&&now-panelStartedAt>15000){panelPending=false;Serial.println("DISPLAY BUSY TIMEOUT");}
 if(!panelPending){
  bool idle=now-lastKeyAt>2500&&uxQueueMessagesWaiting(inputQueue)==0;
  if(dirty){
   ui.now=time(nullptr);renderer.render(ui);applyTheme(canvas.getBuffer());dirty=false;
   if(!shown||memcmp(shown,canvas.getBuffer(),48000)!=0){
    // The panel needs the frame it currently shows as the "old" plane.
    uint32_t start=millis();EPD_3IN97_Display_Partial_Async(canvas.getBuffer(),shown);partialCount++;
    if(shown)memcpy(shown,canvas.getBuffer(),48000);
    panelPending=true;panelStartedAt=millis();Serial.printf("DRAW page=%d send=%lu\n",(int)ui.page,(unsigned long)(panelStartedAt-start));
   }
  }else if(idle&&(partialCount>=8||(partialCount>0&&now-lastFullRefresh>1800000))){
   // Fast full refresh (~1.5 s) clears partial-update ghosting; a slow full
   // refresh every 30 minutes keeps the panel healthy.
   bool slow=now-lastFullRefresh>1800000;
   if(slow){EPD_3IN97_Init();EPD_3IN97_Display_Base_Async(shown?shown:canvas.getBuffer());lastFullRefresh=now;}
   else {EPD_3IN97_Init_Fast();EPD_3IN97_Display_Fast_Base_Async(shown?shown:canvas.getBuffer());}
   partialCount=0;panelPending=true;panelStartedAt=millis();Serial.printf("CLEAN %s\n",slow?"full":"fast");
  }
 }
 delay(10);
}
