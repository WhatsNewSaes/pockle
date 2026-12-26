#pragma once
#include <Adafruit_GFX.h>
#include "InterSmall.h"
#include "InterRead.h"
#include "InterReadS.h"
#include "InterReadL.h"
#include "InterRow.h"
#include "Bible.h"
#include "Weather.h"
#include "Devotional.h"
#include "Core.h"
#include "Voice.h"
#include "Pokedex.h"
#include "TeamLogos.h"
#include "qrcodegen.h"
namespace retro {
enum class Page {Home,Games,Detail,Date,Settings,Wifi,Voice,Standings,Bible,BibleBooks,BibleChapters,Launcher,BibleHome,Weather,Update,Devotional,Translation,TextSize,Schedule,Characters,Character,Pokedex,Pokemon};
// A Bible character card (characters/out/index.json) and the scene plate it shows (scenes/out/<id>.img).
struct Character { std::string id,name,scene,blurb; std::vector<std::string> bullets,passages; };
struct Scene { std::vector<uint8_t> bits; int w=0,h=0; std::string id,credit,passage,caption; };
// A translation installed on the data partition (/bible/<code>/), from /bible/index.json.
struct Translation { std::string code,name,shortName,license,blurb,closest; };
// The launcher is the first screen: the verse of the day (press: the Bible) over the latest scores (press: the sports scoreboard).
// Launcher selections: the weather strip, the Bible row, the five score tabs, the settings gear, and the
// POKEDEX bar along the bottom (only while /dex is loaded).
constexpr int LAUNCH_WEATHER=0,LAUNCH_BIBLE=1,LAUNCH_TAB0=2,LAUNCH_GEAR=7,LAUNCH_POKEDEX=8,LAUNCH_COUNT=9;
constexpr int LAUNCH_WIFI=LAUNCH_COUNT,LAUNCH_WIFI_H=68; // the CONNECT TO WI-FI banner across the top, only while UI::wifiPrompt is set: the stop above the weather strip (the rocker wraps to it from the gear)
// Sports Home selections: tabs 0-4 (ALL, four leagues), the gear, then the rows.
constexpr int HOME_TABS=5,HOME_GEAR=5,HOME_ALL_ROW=6,HOME_PREV=6,HOME_NEXT=7,HOME_ROW=8;
// Bible reader state: the loaded chapter laid out in pages, the page shown, a verse to highlight, and the picker cursors.
struct BibleView { int book=43,chapter=1,page=0,verse=0,pick=0,pickBook=43; std::vector<BiblePage> pages; };
// Reading text: Inter Medium at a 20 px em (capitals about the height of the size-2 pixel font) on 26 px lines.
constexpr int READ_LINE=26,READ_LINES=27;
// The reader's three text sizes (Settings on the Bible home): Inter at 17, 20 and 24 px ems.
struct ReadFace { const GFXfont* font; const GFXglyph* glyphs; int ascent,line,linesPerPage; const char* name; };
static const ReadFace READ_FACES[3]={{&InterReadS,InterReadSGlyphs,InterReadSAscent,22,32,"SMALL"},{&InterRead,InterReadGlyphs,InterReadAscent,26,27,"NORMAL"},{&InterReadL,InterReadLGlyphs,InterReadLAscent,31,23,"LARGE"}};
inline int readWidthFace(int face,const std::string& s){const GFXglyph* g=READ_FACES[face<0?1:face>2?1:face].glyphs;int w=0;for(unsigned char ch:s)if(ch>=32&&ch<=126)w+=g[ch-32].xAdvance;return w;}
inline int readWidth(const std::string& s){return readWidthFace(1,s);}
enum class VoiceState {Idle,Listening,Thinking,Answer,Error};
// Where a team page came from, so BOOT returns there.
struct Origin { Page page=Page::Home; int league=0; std::string date,gameId; bool feed=false; };
struct UI {
 Page page=Page::Home,returnPage=Page::Home;int selected=0,league=0,gameIndex=0,dateOffset=0;Origin origin;
 std::string date="",filter,filterName,apName,apPass,notice,ip;
 bool online=false,fetching=false,failed=false,clockValid=false,storage=true,ap=false,joined=false,feed=false; // joined: the connection came after Wi-Fi setup opened
 int apClients=0; // phones on the hotspot: the setup screen moves to its second step once one joins
 bool wifiPrompt=false; // never set up, or offline past the first seconds of a join: the launcher offers Wi-Fi setup
 bool readPaused=false; // a reading stopped on the reader, waiting to continue
 int64_t now=0,offlineSince=0;Snapshot snapshot;std::vector<Favorite> favorites;GameDetail detail;
 std::vector<RecentGame> recent;int tab=0,listPage=0,battery=-1;bool detailFromHome=false,dark=false,nightSleep=true;
 // Standings for the current league; the page shows `standingsGroup`, up/down flips to `standingsAlt` (-1 = none).
 Standings standings;int standingsGroup=-1,standingsAlt=-1;bool standingsLoading=false;std::string standingsWant; /* 0 = all sports, 1..4 = league+1 */ bool speak=true;VoiceState voice=VoiceState::Idle;std::string voiceHeard,voiceAnswer,voiceNote,voiceTeamId,voiceTeamName;int voiceLeague=-1;
 BibleView bible;BibleRef votd;std::string votdText;Weather weather;std::string updateNote,version;Devotional devotional;bool devotionalLoading=false;int speaking=0;std::string ttsVoice="alloy";std::vector<Translation> translations;std::string bibleCode="bsb";int textSize=1;std::vector<Character> characters;int characterIndex=0;Character card;Scene scene,dayScene;std::vector<DexEntry> dex;std::vector<uint8_t> dexIcons;int dexIndex=0;bool dexOnBoard=false,dexOn=false;DexCard dexCard;Scene dexArt;std::string sample; // John 3:16-18 in the current translation, for the size preview // 0 idle, 1 fetching speech, 2 playing
};
// Launcher geometry shared by the renderer and the recent-games builder: the
// verse takes up to seven lines, the SPORTS bar follows, rows fill the rest.
inline int smallTextWidth(const std::string& s){int w=0;for(unsigned char ch:s)if(ch>=32&&ch<=126)w+=InterSmallGlyphs[ch-32].xAdvance;return w;}
// The devotional page is a column: the day's picture and its caption, the reference and verse, the title, the sections,
// then the three buttons. Taller than the panel, it scrolls with the rocker in DEVO_STEP moves; the last move lands on the buttons.
constexpr int DEVO_STEP=400;
struct DevoLayout { int height=800,buttonsY=732,scrolls=0; int offsetFor(int sel) const {return sel<scrolls?std::min(sel*DEVO_STEP,height-800):height-800;} };
inline DevoLayout devotionalLayout(const UI& u){
 DevoLayout L;const Devotional& d=u.devotional;if(!d.valid)return L;
 auto lines=[&](const std::string& t,int w,int m){return int(wrapWidth(t,readWidth,w,m).size());};
 int y=12;
 if(u.dayScene.w>0&&!u.dayScene.bits.empty()){y+=u.dayScene.h+10;y+=int(wrapWidth(u.dayScene.caption,smallTextWidth,456,2).size())*16;y+=10;}
 y+=34+lines(d.verse,456,4)*READ_LINE+10+18+42;
 y+=26+lines(d.truth,456,3)*READ_LINE+22;
 for(const auto& p:d.points)y+=lines(p,430,2)*READ_LINE+8;
 y+=14+26+lines(d.apply,456,4)*READ_LINE+22+26+lines(d.prayer,456,4)*READ_LINE+22;
 L.buttonsY=std::max(732,y);L.height=std::max(800,L.buttonsY+68);
 if(L.height>800)L.scrolls=(L.height-800+DEVO_STEP-1)/DEVO_STEP;
 return L;
}
inline std::vector<std::string> launcherVerseLines(const UI& u){return u.votd.valid()?wrapWidth(u.votdText,readWidth,456,7):std::vector<std::string>{};}
inline int launcherSportsBar(const UI& u){return (u.wifiPrompt?LAUNCH_WIFI_H:0)+110+std::max(1,(int)launcherVerseLines(u).size())*READ_LINE;}
inline int launcherScoresTop(const UI& u){return launcherSportsBar(u)+48;}
inline int launcherCount(const UI& u){return LAUNCH_COUNT+1;} // every stop; launcherHas says which are showing
inline int settingsCount(const UI& u){return u.dexOnBoard?10:9;} // the POKEDEX switch is last, and only on a board that has its files
inline bool launcherHas(const UI& u,int sel){return sel==LAUNCH_WIFI?u.wifiPrompt:sel==LAUNCH_POKEDEX?!u.dex.empty():sel>=0&&sel<LAUNCH_COUNT;}
// The scores end above the POKEDEX bar when it is there.
inline int launcherBottom(const UI& u){return u.dex.empty()?780:732;}
inline std::vector<int> visibleGames(const UI& u){std::vector<int> a;for(size_t i=0;i<u.snapshot.games.size();i++)if(matches(u.snapshot.games[i],u.filter))a.push_back(i);return a;}
inline bool isFavorite(const UI& u,const Team& t){for(const auto& f:u.favorites)if(f.league==u.league&&f.id==t.id)return true;return false;}
// The MINE tab shows every league until a team is followed; a line above the list says how.
inline int mineHint(const UI& u){return u.favorites.empty()?24:0;}
// Scoreboard list layout shared by the renderer and the navigation: visible
// games, week dividers, and page boundaries packed by height.
struct GamesLayout {
 struct Item{int pos;std::string header;};
 int top=0,avail=0;bool team=false,feedLeague=false;std::vector<int> ids;std::vector<Item> items;std::vector<int> pages;
 static constexpr int rowH=56,hdrH=28;
 int pageOf(int pos)const{int item=0;for(size_t i=0;i<items.size();i++)if(items[i].pos==pos)item=i;int p=0;for(size_t i=0;i<pages.size();i++)if(pages[i]<=item)p=i;return p;}
 int firstGame(int page)const{if(pages.empty())return -1;int from=pages[std::min(page,(int)pages.size()-1)],to=page+1<(int)pages.size()?pages[page+1]:(int)items.size();for(int i=from;i<to;i++)if(items[i].pos>=0)return items[i].pos;return -1;}
};
inline GamesLayout layoutGames(const UI& u){
 GamesLayout L;int y=u.online?20:86;L.team=!u.filter.empty();L.feedLeague=u.feed&&!L.team;
 if(u.page==Page::Home){L.top=68;L.avail=768-L.top;} // league tab on Home: the list starts right under the tab row
 else if(u.page==Page::Launcher){L.top=launcherScoresTop(u);L.avail=launcherBottom(u)-L.top;} // launcher: under the verse and the tab strip
 else{L.top=L.team?y+76:L.feedLeague?y+50:y+78;L.avail=(L.team?620:768)-L.top;}
 // Live games first, then what is next, then results; section headers when there is more than one
 // section, with football's week dividers inside the sections.
 {const std::vector<int> raw=visibleGames(u);const auto order=sectionedOrder(u.snapshot,raw,!L.team);
  bool multi=false;for(size_t i=1;i<order.size();i++)if(order[i].section!=order[0].section)multi=true;
  std::string lastWeek;Section lastSection=Section::Live;bool first=true;
  for(const auto& o:order){const Game& g=u.snapshot.games[raw[o.pos]];const std::string week=weekLabel(u.league,g);
   if(first||o.section!=lastSection){if(multi){std::string h=sectionName(o.section);if(!week.empty())h+=" - "+week;L.items.push_back({-1,h});}else if(!week.empty())L.items.push_back({-1,week});lastWeek=week;lastSection=o.section;first=false;}
   else if(!week.empty()&&week!=lastWeek){L.items.push_back({-1,week});lastWeek=week;}
   L.items.push_back({(int)L.ids.size(),""});L.ids.push_back(raw[o.pos]);}}
 L.pages.push_back(0);int used=0;
 for(size_t i=0;i<L.items.size();i++){int ih=L.items[i].pos<0?L.hdrH:L.rowH,need=L.items[i].pos<0?L.hdrH+L.rowH:L.rowH;if(used+need>L.avail){L.pages.push_back(i);used=0;}used+=ih;}
 return L;
}
class Renderer {
 GFXcanvas1& c;
 void text(int x,int y,std::string s,int size=2,int color=0,int max=36){s=clean(s,max);c.setTextSize(size);c.setTextColor(color);c.setCursor(x,y);c.print(s.c_str());}
 // While a matchup's details load: the league's ball bouncing along a dotted arc.
 void loadingArt(int y,int league){
  const int x0=100,x1=330,top=y+8,base=y+70; // ball boxes are 50 px; the arc runs through their centers
  for(int x=x0+25;x<=x1+25;x+=6){double t=double(x-x0-25)/(x1-x0);int cy=base+24-int((base-top)*4*t*(1-t));c.drawPixel(x,cy,0);}
  const int bx[]={x0,(x0+x1)/2,x1},by[]={base,top,base};for(int i=0;i<3;i++)ball(bx[i],by[i],league,0);
  c.drawFastHLine(x0-4,base+50,x1-x0+58,0); // the ground
  center(base+64,"LOADING STATS...",2);
 }
 // The pixel font has no bold face: drawing twice one pixel apart stands in for it.
 void bold(int x,int y,const std::string& s,int size=2,int color=0,int max=36){text(x,y,s,size,color,max);text(x+1,y,s,size,color,max);}
 // Secondary text in Inter Medium at 12 px (proportional, ~9 px caps): easier
 // to read than a pixel font at this size and still lighter than a size-2 label.
 int smallWidth(const std::string& s){int w=0;for(unsigned char ch:s)if(ch>=32&&ch<=126)w+=InterSmallGlyphs[ch-32].xAdvance;return w;}
 std::string fitSmall(std::string s,int maxWidth){while(!s.empty()&&smallWidth(s)>maxWidth)s.pop_back();return s;}
 void small(int x,int y,std::string s,int color=0,int maxWidth=432){
  s=fitSmall(clean(s,120),maxWidth);c.setFont(&InterSmall);c.setTextSize(1);c.setTextColor(color);c.setCursor(x,y+InterSmallAscent);c.print(s.c_str());c.setFont(nullptr);
 }
 // Body text for reading (see READ_LINE).
 void readFace(int face,int x,int y,std::string s,int color=0,int maxWidth=456){
  const ReadFace& f=READ_FACES[face<0?1:face>2?1:face];s=clean(s,400);while(!s.empty()&&readWidthFace(face,s)>maxWidth)s.pop_back();
  c.setFont(f.font);c.setTextSize(1);c.setTextColor(color);c.setCursor(x,y+f.ascent);c.print(s.c_str());c.setFont(nullptr);
 }
 void read(int x,int y,std::string s,int color=0,int maxWidth=456){readFace(1,x,y,s,color,maxWidth);}
 // Weather glyphs, 28 px times `s` (see weatherIcon for the numbering); `ink` is the drawing color.
 void weatherGlyph(int x,int y,int kind,int s=1,int ink=0){
  const int cx=x+14*s,cy=y+14*s,paper=ink?0:1;
  auto cloud=[&](int dx,int dy){c.fillCircle(cx+(dx-5)*s,cy+(dy+3)*s,5*s,ink);c.fillCircle(cx+(dx+1)*s,cy+(dy-1)*s,6*s,ink);c.fillCircle(cx+(dx+7)*s,cy+(dy+4)*s,4*s,ink);c.fillRect(cx+(dx-5)*s,cy+(dy+3)*s,12*s,6*s,ink);};
  auto sun=[&](int sx,int sy,int r){c.fillCircle(sx,sy,r*s,ink);for(int i=0;i<8;i++){double a=i*3.14159/4;for(int t=0;t<s;t++)c.drawLine(sx+int((r+3)*s*cos(a))+t,sy+int((r+3)*s*sin(a)),sx+int((r+6)*s*cos(a))+t,sy+int((r+6)*s*sin(a)),ink);}};
  switch(kind){
   case 0:sun(cx,cy,6);break;
   case 1:c.fillCircle(cx,cy,9*s,ink);c.fillCircle(cx+5*s,cy-4*s,8*s,paper);break;
   case 2:sun(cx-4*s,cy-4*s,4);cloud(3,3);break;
   case 3:cloud(0,0);break;
   case 4:cloud(0,-4);for(int i=0;i<3;i++)for(int t=0;t<s;t++)c.drawLine(cx+(-6+i*6)*s+t,cy+8*s,cx+(-8+i*6)*s+t,cy+13*s,ink);break;
   case 5:cloud(0,-4);for(int i=0;i<3;i++)c.fillRect(cx+(-7+i*6)*s,cy+10*s,2*s,2*s,ink);break;
   case 6:cloud(0,-4);c.fillTriangle(cx+1*s,cy+5*s,cx-4*s,cy+12*s,cx+1*s,cy+11*s,ink);c.fillTriangle(cx+1*s,cy+9*s,cx+5*s,cy+7*s,cx-1*s,cy+15*s,ink);break;
   default:for(int i=0;i<3;i++)c.fillRect(cx+(-10+(i==1?3:0))*s,cy+(-5+i*5)*s,(i==1?14:20)*s,s,ink);break;
  }
 }
 // A Poke Ball, radius r centred on (cx,cy): top half filled, a band and a button across the middle.
 void pokeball(int cx,int cy,int r,int ink){const int paper=ink?0:1;c.fillCircle(cx,cy,r,ink);c.fillCircle(cx,cy,r-2,paper);
  for(int yy=-r+2;yy<0;yy++){const int half=int(std::sqrt(double((r-2)*(r-2)-yy*yy)));c.drawFastHLine(cx-half,cy+yy,2*half+1,ink);}
  c.fillRect(cx-r,cy-1,2*r+1,3,ink);c.fillCircle(cx,cy,r/3+1,ink);c.fillCircle(cx,cy,r/3-1,paper);}
 // The score tabs and the settings gear; `cursor` is 0-4 for a tab, 5 for the gear, -1 for none.
 // A five-point star, filled: the followed-teams tab.
 void star(int cx,int cy,int r,int ink){int px[10],py[10];for(int i=0;i<10;i++){const double a=-1.5707963+i*0.6283185;const double rr=i%2?r*0.42:r;px[i]=cx+int(std::round(rr*cos(a)));py[i]=cy+int(std::round(rr*sin(a)));}
  for(int i=0;i<10;i+=2)c.fillTriangle(px[i],py[i],px[(i+1)%10],py[(i+1)%10],px[(i+9)%10],py[(i+9)%10],ink);c.fillTriangle(px[1],py[1],px[3],py[3],px[5],py[5],ink);c.fillTriangle(px[1],py[1],px[5],py[5],px[7],py[7],ink);c.fillTriangle(px[1],py[1],px[7],py[7],px[9],py[9],ink);}
 void tabStrip(int y,int activeTab,int cursor,int64_t now){
  for(int i=0;i<HOME_TABS;i++){int x=12+i*79;bool active=activeTab==i,cur=cursor==i;const char* label=i==0?"MINE":leagues[tabLeague(i,now)].tab;
   c.fillRect(x,y,79,40,active?0:1);c.drawRect(x,y,79,40,0);if(cur&&!active)c.drawRect(x+2,y+2,75,36,0);
   if(cur&&active)c.drawRect(x+3,y+3,73,34,1);
   if(i==0)star(x+39,y+20,12,active?1:0);else{int w=int(strlen(label))*12;text(x+(79-w)/2,y+12,label,2,active?1:0);}}
  const bool sel=cursor==HOME_GEAR;const int x=407,cx=437,cy=y+20,color=sel?1:0;c.fillRect(x,y,61,40,sel?0:1);c.drawRect(x,y,61,40,0);
  for(int t=0;t<8;t++){double a=t*3.14159/4;int tx=cx+int(11*cos(a)),ty=cy+int(11*sin(a));c.fillRect(tx-2,ty-2,5,5,color);}
  c.fillCircle(cx,cy,9,color);c.fillCircle(cx,cy,4,sel?0:1);
 }
 void wifiGlyph(int x,int y,int ink){for(int r:{7,13,19})for(double a=-2.4;a<=-0.74;a+=0.01)for(int t=0;t<3;t++)c.drawPixel(x+int((r+t)*cos(a)),y+int((r+t)*sin(a)),ink);c.fillCircle(x,y,3,ink);} // three arcs over a dot; (x,y) is the dot
 // One page of a league scoreboard (week dividers and rows) with no cursor, for the launcher.
 void leaguePage(const UI& u){
  const GamesLayout L=layoutGames(u);
  if(L.ids.empty()){center(L.top+90,u.snapshot.updated?"NO GAMES SAVED":"NO SAVED SCORES",3);center(L.top+150,u.online?(u.fetching?"FETCHING THE LATEST...":"NOTHING IN THIS WINDOW"):"CONNECT WI-FI TO LOAD SCORES",2);return;}
  const int last=L.pages.size()>1?L.pages[1]:(int)L.items.size();int ry=L.top;
  for(int i=0;i<last;i++){const auto& it=L.items[i];
   if(it.pos<0){std::string s=" "+it.header+" ";int w=int(s.size())*12;c.fillRect(16,ry+13,448,3,0);c.fillRect(240-w/2,ry+6,w+1,16,1);text(240-w/2,ry+6,s,2);text(240-w/2+1,ry+6,s,2);ry+=L.hdrH;continue;}
   const bool beforeDivider=i+1<last&&L.items[i+1].pos<0;
   gameRow(ry,u.league,u.snapshot.games[L.ids[it.pos]],false,state(u,u.snapshot.games[L.ids[it.pos]]),!beforeDivider);ry+=L.rowH;}
 }
 // Recent games grouped by league with dividers; selBase < 0 draws them without a cursor.
 void recentList(const UI& u,int ry,int selBase){
  if(u.favorites.empty()){smallCenter(240,ry+2,"FOLLOW A TEAM: HOLD THE ROCKER AND SAY \"FOLLOW THE BEARS\"");ry+=mineHint(u);}
  std::string lastGroup="\x01";
  for(size_t i=0;i<u.recent.size();i++){const auto& rg=u.recent[i];const int64_t start=isoEpoch(rg.game.start);
   const std::string group=rg.header.empty()?leagues[rg.league].name:upperText(rg.header); // a divider per followed team, or per league when nobody is followed
   if(group!=lastGroup){std::string s=" "+clean(group,34)+" ";int w=int(s.size())*12;c.fillRect(16,ry+13,448,3,0);c.fillRect(240-w/2,ry+6,w+1,16,1);text(240-w/2,ry+6,s,2);text(240-w/2+1,ry+6,s,2);ry+=28;lastGroup=group;}
   if(ry+56>770)break;
   std::string status=rg.next?"NEXT: "+dayLabel(start,u.now)+" "+clockLabel(start):dayLabel(start,u.now)+" "+(rg.game.state=="in"&&!u.online?"SAVED ":"")+compactStatus(rg.game.status);
   const bool beforeDivider=i+1<u.recent.size()&&(u.recent[i+1].league!=rg.league||u.recent[i+1].header!=rg.header);
   gameRow(ry,rg.league,rg.game,selBase>=0&&u.selected==selBase+(int)i,status,!beforeDivider);ry+=56;}
  if(u.recent.empty()){
   if(!u.favorites.empty()){center(ry+70,"NO GAMES FOR YOUR TEAMS",3);center(ry+130,u.online?"THEIR NEXT GAMES WILL SHOW HERE":"CONNECT WI-FI TO LOAD SCORES",2);}
   else{center(ry+70,"NO RECENT GAMES YET",3);center(ry+130,u.online?"LOADING SCORES...":"CONNECT WI-FI TO LOAD SCORES",2);}}
 }
 // The day/status line under a matchup: Inter SemiBold at 13 px, a step heavier than the captions.
 int rowWidth(const std::string& s){int w=0;for(unsigned char ch:s)if(ch>=32&&ch<=126)w+=InterRowGlyphs[ch-32].xAdvance;return w;}
 void rowStatus(int cx,int y,std::string s,int color,int maxWidth){
  s=clean(s,120);while(!s.empty()&&rowWidth(s)>maxWidth)s.pop_back();
  c.setFont(&InterRow);c.setTextSize(1);c.setTextColor(color);c.setCursor(cx-rowWidth(s)/2,y+InterRowAscent);c.print(s.c_str());c.setFont(nullptr);
 }
 void smallCenter(int cx,int y,const std::string& s,int color=0,int maxWidth=432){std::string t=fitSmall(clean(s,120),maxWidth);small(cx-smallWidth(t)/2,y,t,color,maxWidth);}
 void center(int y,std::string s,int size=2){s=clean(s,440/(6*size));text((480-int(s.size())*6*size)/2,y,s,size);}
 // A QR code centered at the given top edge, sized to fit the width given; returns its height (0 if the text would not fit).
 int qr(int top,const std::string& s,int width){
  uint8_t code[qrcodegen_BUFFER_LEN_FOR_VERSION(10)],tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
  if(!qrcodegen_encodeText(s.c_str(),tmp,code,qrcodegen_Ecc_MEDIUM,1,10,qrcodegen_Mask_AUTO,true))return 0;
  const int n=qrcodegen_getSize(code),scale=std::max(2,width/(n+8)),side=n*scale,x0=(480-side)/2; // the eight modules are the quiet zone on each side
  for(int y=0;y<n;y++)for(int x=0;x<n;x++)if(qrcodegen_getModule(code,x,y))c.fillRect(x0+x*scale,top+y*scale,scale,scale,0);
  return side;
 }
 void row(int y,std::string label,bool selected,int size=2){
  c.fillRect(12,y,456,54,selected?0:1);c.drawRect(12,y,456,54,0);
  if(selected)text(22,y+18,">",2,1);text(46,y+18,label,size,selected?1:0,32);
 }
 void ball(int x,int y,int kind,int color){
  if(kind==1||kind==3){c.drawRoundRect(x,y+8,50,30,13,color);c.drawFastHLine(x+13,y+23,24,color);for(int i=0;i<4;i++)c.drawFastVLine(x+18+i*5,y+18,10,color);}
  else {c.drawCircle(x+25,y+24,23,color);c.drawCircle(x+25,y+24,22,color);if(kind==0){for(int i=0;i<5;i++){c.drawFastHLine(x+10,y+8+i*8,7,color);c.drawFastHLine(x+34,y+8+i*8,7,color);}}else {c.drawFastVLine(x+25,y+2,45,color);c.drawFastHLine(x+3,y+24,45,color);c.drawRect(x+13,y+8,24,32,color);}}
 }
 void logo(int x,int y,int size,int league,const std::string& id,const std::string& abbr){
  // White logo badges stay recognizable on both normal and selected cards.
  c.fillRect(x,y,size,size,1);
  const uint8_t* bits=findLogo(league,id);
  if(bits){for(int yy=0;yy<size;yy++)for(int xx=0;xx<size;xx++){
   int sx=xx*96/size,sy=yy*96/size;if(bits[sy*12+sx/8]&(0x80>>(sx%8)))c.drawPixel(x+xx,y+yy,0);
  }}else{c.drawRect(x+2,y+2,size-4,size-4,0);auto label=clean(abbr.empty()?"?":abbr,4);int scale=size>=96?3:1;text(x+(size-label.size()*6*scale)/2,y+size/2-4*scale,label,scale);}
 }
 // The only banner: shown while Wi-Fi is down, with when it dropped and how old the scores are.
 void offline(const UI& u,int y){
  c.fillRect(8,y,464,56,0);std::string since="OFFLINE - SAVED SCORES";
  if(u.offlineSince){std::string day=dayLabel(u.offlineSince,u.now);since="OFFLINE SINCE "+(day=="TODAY"?"":day+" ")+clockLabel(u.offlineSince);}
  text(20,y+9,since,2,1);text(20,y+36,"SCORES FROM "+stamp(u.snapshot.updated),1,1,48);
 }
 // Fits 17 characters at size 2: day (in the feed) plus a compact status.
 std::string state(const UI& u,const Game& g){
  const int64_t start=isoEpoch(g.start);const bool multiDay=u.snapshot.span>0||!u.snapshot.team.empty();
  const std::string day=multiDay?dayLabel(start,u.now)+" ":"";
  if(g.state=="pre")return day+clockLabel(start);
  if(g.state=="in"&&!fresh(u.snapshot,u.now,u.online,u.failed))return "SAVED "+compactStatus(g.status);
  return day+compactStatus(g.status);
 }
 // One scoreboard row: away score / logo / matchup + status / logo / home score.
 void gameRow(int ry,int league,const Game& g,bool sel,const std::string& status,bool underline=true){
  const int rowH=56,color=sel?1:0; // 56 px: a few pixels of air above and below the matchup line
  if(sel)c.fillRect(12,ry,456,rowH,0);else if(underline)c.drawFastHLine(16,ry+rowH-1,448,0);
  auto a=score(g,g.away),h=score(g,g.home);
  text(84-int(a.size())*18,ry+16,a,3,color,4);logo(88,ry+7,42,league,g.away.id,g.away.abbr);
  logo(350,ry+7,42,league,g.home.id,g.home.abbr);text(396,ry+16,h,3,color,4);
  auto side=[&](const Team& t){return (t.rank?"#"+std::to_string(t.rank)+" ":"")+clean(t.abbr,4);};
  std::string vs=side(g.away)+" @ "+side(g.home);text(240-int(vs.size())*6,ry+10,vs,2,color,18); // college rows carry the Top-25 rank
  rowStatus(240,ry+32,status,color,216);
 }
 static std::string upperAbbrLabel(std::string s){for(auto& c:s)c=toupper((unsigned char)c);return s;}
 // Standings table: rank, logo, team, record, pct or games behind, streak.
 void standingsPage(const UI& u){
  int y=20;if(!u.online){offline(u,y);y+=66;}
  if(u.standingsGroup<0||u.standingsGroup>=(int)u.standings.groups.size()){
   center(y+180,"STANDINGS",3);center(y+250,u.standingsLoading?"LOADING...":u.online?"NOT AVAILABLE YET":"CONNECT WI-FI TO LOAD",2);if(!u.standingsWant.empty())center(y+300,upperAbbrLabel(u.standingsWant),2);return;}
  const auto& g=u.standings.groups[u.standingsGroup];
  // Conferences go by abbreviation (NFC, AL), divisions by name; the hint names the other view.
  auto label=[&](const StandingsGroup& x){return upperAbbrLabel(x.parent<0&&x.abbr.size()>=2?x.abbr:x.name);};
  c.fillRect(12,y,456,40,0);std::string title=clean(label(g),18);text(24,y+12,title,2,1,18);
  if(u.standingsAlt>=0){std::string hint=clean("UP/DOWN: "+label(u.standings.groups[u.standingsAlt]),(440-int(title.size())*12-24)/12);text(460-int(hint.size())*12,y+12,hint,2,1,36);}
  const bool college=isCollege(u.league),nfl=u.league==1;
  small(20,y+48,"#");small(88,y+48,"TEAM");small(224,y+48,college?"OVERALL":"W-L");small(304,y+48,college?"CONF":nfl?"PCT":"GB");small(388,y+48,"STRK");
  c.drawFastHLine(16,y+62,448,0);
  int ry=y+66;const int rowH=36;
  for(size_t i=0;i<g.rows.size()&&ry+rowH<=790;i++){const auto& r=g.rows[i];const bool mine=r.id==u.filter;
   if(mine)c.fillRect(12,ry,456,rowH,0);const int color=mine?1:0;
   text(20,ry+10,std::to_string(i+1),2,color,2);logo(48,ry+3,30,u.league,r.id,r.abbr);text(88,ry+10,clean(r.abbr,6),2,color,6);
   text(224,ry+10,r.record,2,color,7);text(304,ry+10,college?r.extra:nfl?r.pct:r.extra,2,color,6);text(388,ry+10,r.streak,2,color,4);
   if(!mine)c.drawFastHLine(16,ry+rowH-1,448,0);ry+=rowH;}
  small(20,776,stamp(u.standings.updated).insert(0,"AS OF "));
 }
 // Matchup page status always carries the day.
 std::string fullState(const UI& u,const Game& g){
  const int64_t start=isoEpoch(g.start);const std::string day=dayLabel(start,u.now)+" ";
  if(g.state=="pre")return day+clockLabel(start);
  if(g.state=="in"&&!fresh(u.snapshot,u.now,u.online,u.failed))return "SAVED "+compactStatus(g.status);
  return day+compactStatus(g.status);
 }
 // Line score, sport-specific stat lines, and the headline at the 12x16 size.
 void statBlock(const UI& u,const Game& g,int& y,int limit){
  const GameDetail& d=u.detail;const size_t n=std::min(std::max(d.awayLine.size(),d.homeLine.size()),size_t(12));const bool baseball=u.league==0;const int x0=28,lh=24;
  auto rule=[&](){y+=10;c.drawFastHLine(16,y,448,0);y+=16;}; // breathing room on both sides of each rule
  rule();
  if(n&&y+3*lh<=limit){
   // Centered by its real width: label column, one column per period, then the totals.
   const int cw=n>6?24:36,width=64+int(n)*cw+12+(baseball?96:36),lx=std::max(20,240-width/2),x1=lx+64,xt=x1+int(n)*cw+12;
   for(size_t i=0;i<n;i++)text(x1+int(i)*cw,y,std::to_string(i+1),2);
   text(xt,y,baseball?"R":"T",2);if(baseball){text(xt+36,y,"H",2);text(xt+72,y,"E",2);}y+=lh;
   const Team* ts[]={&g.away,&g.home};const std::vector<int>* ls[]={&d.awayLine,&d.homeLine};const std::string* hs[]={&d.awayHits,&d.homeHits};const std::string* es[]={&d.awayErrors,&d.homeErrors};
   for(int t=0;t<2;t++){bold(lx,y,clean(ts[t]->abbr,4),2);for(size_t i=0;i<ls[t]->size()&&i<n;i++)text(x1+int(i)*cw,y,std::to_string((*ls[t])[i]),2);
    text(xt,y,score(g,*ts[t]),2);if(baseball){text(xt+36,y,*hs[t],2,0,2);text(xt+72,y,*es[t],2,0,2);}y+=lh;}
   rule();
  }
  if(!d.stats.empty()&&y+2*lh<=limit){ // label | away | home, abbreviations as the header row
   bold(116,y,clean(g.away.abbr,4),2);bold(300,y,clean(g.home.abbr,4),2);y+=lh;
   for(const auto& s:d.stats){if(y+lh>limit)return;bold(x0,y,s.label,2,0,7);text(116,y,s.away.empty()?"-":s.away,2,0,13);text(300,y,s.home.empty()?"-":s.home,2,0,13);y+=lh;}
  }
  if(!d.headline.empty()&&y+2*lh+14<=limit){rule();std::string h=d.headline;
   for(int l=0;l<3&&!h.empty()&&y+lh<=limit;l++){size_t cut=h.size()<=36?h.size():h.rfind(' ',36);if(cut==std::string::npos||cut==0)cut=36;std::string line=h.substr(0,cut);h=h.size()>cut?h.substr(cut+(h[cut]==' '?1:0)):"";
    if(!h.empty()&&(l==2||y+2*lh>limit))line=clean(line+" "+h,36),h.clear();text(x0,y,line,2,0,36);y+=lh;}}
 }
 public:
 explicit Renderer(GFXcanvas1& canvas):c(canvas){c.setRotation(3);}
 // What the panel shows while asleep: the verse of the day, large and centered
 // under the top banner the caller adds (falls back to the current page).
 void sleepVerse(const UI& u){
  if(!u.votd.valid()){render(u);return;}
  c.fillScreen(1);c.setTextWrap(false);int top=52;
  if(u.dayScene.w>0&&!u.dayScene.bits.empty()){ // the day's picture under the banner, its caption beneath
   const int x=(480-u.dayScene.w)/2;c.drawBitmap(x,66,u.dayScene.bits.data(),u.dayScene.w,u.dayScene.h,0);c.drawRect(x-1,65,u.dayScene.w+2,u.dayScene.h+2,0);top=66+u.dayScene.h+10;
   for(const auto& cl:wrapWidth(u.dayScene.caption,[&](const std::string& s){return smallWidth(s);},440,2)){small(240-smallWidth(cl)/2,top,cl,0,440);top+=16;}
  }
  const auto lines=wrapLines(u.votdText,36,16);const int total=76+int(lines.size())*24;int y=top+(800-top-total)/2;
  center(y,"VERSE OF THE DAY",2);center(y+30,bibleRefLabel(u.votd),3);y+=76;
  for(const auto& line:lines){center(y,line,2);y+=24;}
 }
 void render(const UI& u){
  c.fillScreen(1);c.setTextWrap(false); // no outer frame: the panel edge is the border
  if(u.page==Page::Home){
   // Tabs: all sports or one league. Moving onto a tab switches the list; pressing a league tab opens its full scoreboard.
   const bool inLeagueList=u.tab>0&&u.selected>=HOME_PREV; // the paging bar replaces the tab row while browsing a league
   if(!inLeagueList)tabStrip(20,u.tab,u.selected<=HOME_GEAR?u.selected:-1,u.now);
   if(u.tab==0)recentList(u,68,HOME_ALL_ROW);
   else{ // a league tab: the full scoreboard with PREV / NEXT buttons, then the rows
    const GamesLayout L=layoutGames(u);const int pages=(int)L.pages.size();
    const int page=u.selected>HOME_NEXT?L.pageOf(u.selected-HOME_ROW):std::min(u.listPage,pages-1);
    std::string label=std::string(leagues[u.league].name)+" "+std::to_string(page+1)+"/"+std::to_string(pages);
    if(inLeagueList){ // the paging buttons take the tab row once you press into the tab
     c.drawRect(12,20,456,40,0);const bool prev=u.selected==HOME_PREV,next=u.selected==HOME_NEXT;
     c.fillRect(12,20,120,40,prev?0:1);c.drawRect(12,20,120,40,0);text(36,32,"< PREV",2,prev?1:0);
     c.fillRect(348,20,120,40,next?0:1);c.drawRect(348,20,120,40,0);text(372,32,"NEXT >",2,next?1:0);
     text(240-int(label.size())*6,32,label,2,0,17);
    }
    if(L.ids.empty()){center(300,u.snapshot.updated?"NO GAMES SAVED":"NO SAVED SCORES",3);center(360,u.online?(u.fetching?"FETCHING THE LATEST...":"NOTHING IN THIS WINDOW"):"CONNECT WI-FI TO LOAD SCORES",2);}
    else{
     int first=L.pages[page],last=page+1<pages?L.pages[page+1]:(int)L.items.size(),ry=L.top,gFirst=-1,gLast=-1;
     for(int i=first;i<last;i++){const auto& it=L.items[i];
      if(it.pos<0){std::string s=" "+it.header+" ";int w=int(s.size())*12;c.fillRect(16,ry+13,448,3,0);c.fillRect(240-w/2,ry+6,w+1,16,1);text(240-w/2,ry+6,s,2);text(240-w/2+1,ry+6,s,2);ry+=L.hdrH;continue;}
      if(gFirst<0)gFirst=it.pos;gLast=it.pos;const bool beforeDivider=i+1<last&&L.items[i+1].pos<0;
      gameRow(ry,u.league,u.snapshot.games[L.ids[it.pos]],u.selected==it.pos+HOME_ROW,state(u,u.snapshot.games[L.ids[it.pos]]),!beforeDivider);ry+=L.rowH;}
     if(gFirst>=0)text(16,776,"GAMES "+std::to_string(gFirst+1)+"-"+std::to_string(gLast+1)+" OF "+std::to_string(L.ids.size())+"   PAGE "+std::to_string(page+1)+"/"+std::to_string(pages),1);
    }
   }
   if(!u.online)small(380,776,"WI-FI OFF");
  }else if(u.page==Page::Games){
   int y=20;if(!u.online){offline(u,y);y+=66;}
   const GamesLayout L=layoutGames(u);const int pages=(int)L.pages.size();
   const int page=u.selected>0?L.pageOf(u.selected-1):std::min(u.listPage,pages-1);
   if(L.team){ // Team page: small logo, name, record and place; standings rows sit at the bottom.
    logo(12,y,60,u.league,u.filter,u.filterName.substr(0,3));text(84,y+8,u.filterName,2,0,31);
    int d=-1,c=-1;if(u.standings.league==u.league)teamGroups(u.standings,u.filter,d,c);const int n=(int)L.ids.size();
    std::string sub=leagues[u.league].name;
    if(d>=0||c>=0){const auto& grp=u.standings.groups[d>=0?d:c];for(size_t i=0;i<grp.rows.size();i++)if(grp.rows[i].id==u.filter){
      const int p=i+1;const char* suf=(p%100>=11&&p%100<=13)?"TH":p%10==1?"ST":p%10==2?"ND":p%10==3?"RD":"TH";
      sub=grp.rows[i].record+"  -  "+std::to_string(p)+suf+" IN "+upperAbbrLabel(grp.parent<0&&grp.abbr.size()>=2?grp.abbr:grp.name);break;}}
    small(84,y+36,sub,0,372);
    if(d>=0||c>=0){int ry=632;if(d>=0){row(ry,upperAbbrLabel(u.standings.groups[d].name)+" STANDINGS",u.selected==n+1);ry+=58;}
     if(c>=0)row(ry,upperAbbrLabel(u.standings.groups[c].abbr.size()>=2?u.standings.groups[c].abbr:u.standings.groups[c].name)+" STANDINGS",u.selected==n+(d>=0?2:1));}
    else row(690,u.standingsLoading?"STANDINGS: LOADING...":"STANDINGS",u.selected==n+1);
   }else if(L.feedLeague){ // League feed: a page bar instead of a banner (selection 0 cycles pages).
    const bool sel=u.selected==0;c.fillRect(12,y,456,40,sel?0:1);c.drawRect(12,y,456,40,0);
    text(24,y+12,std::string(leagues[u.league].name)+"  PAGE "+std::to_string(page+1)+"/"+std::to_string(pages),2,sel?1:0,20);
    std::string hint=pages>1?"PRESS: NEXT PAGE":"";text(460-int(hint.size())*12,y+12,hint,2,sel?1:0,16);
   }else{
    row(y,std::string(leagues[u.league].name)+" / "+prettyDate(u.date),u.selected==0);
    text(20,y+63,"SELECT DATE ABOVE TO CHANGE DAY",1);
   }
   if(L.ids.empty()){
    center(y+170,u.snapshot.updated?(u.feed?"NO RECENT GAMES":"NO GAMES TODAY"):"NO SAVED SCORES",3);
    center(y+229,u.filter.empty()?"UP/DOWN: PICK ANOTHER DAY":"NO GAMES FOR THIS TEAM YET",2);
    center(y+281,u.online?(u.fetching?"FETCHING THE LATEST...":"SELECT DATE OR CHECK WI-FI"):"CONNECT WI-FI TO LOAD SCORES",2);
   }else{
    // Dense scoreboard: one row per game; football leagues get a divider wherever the week changes.
    int first=L.pages[page],last=page+1<pages?L.pages[page+1]:(int)L.items.size(),ry=L.top,gFirst=-1,gLast=-1;
    for(int i=first;i<last;i++){
     const auto& it=L.items[i];
     if(it.pos<0){std::string s=" "+it.header+" ";int w=int(s.size())*12;c.fillRect(16,ry+13,448,3,0);c.fillRect(240-w/2,ry+6,w+1,16,1);text(240-w/2,ry+6,s,2);text(240-w/2+1,ry+6,s,2);ry+=L.hdrH;continue;}
     if(gFirst<0)gFirst=it.pos;gLast=it.pos;
     const bool beforeDivider=i+1<last&&L.items[i+1].pos<0; // the week divider separates on its own
     gameRow(ry,u.league,u.snapshot.games[L.ids[it.pos]],u.selected==it.pos+1,state(u,u.snapshot.games[L.ids[it.pos]]),!beforeDivider);
     ry+=L.rowH;
    }
    if(gFirst>=0)text(16,776,"GAMES "+std::to_string(gFirst+1)+"-"+std::to_string(gLast+1)+" OF "+std::to_string(L.ids.size())+"   PAGE "+std::to_string(page+1)+"/"+std::to_string(pages),1);
   }
  }else if(u.page==Page::Detail){
   int y=20;if(!u.online){offline(u,y);y+=66;}
   if(u.gameIndex<(int)u.snapshot.games.size()){
    const auto& g=u.snapshot.games[u.gameIndex];const bool has=u.detail.id==g.id;
    // Logos near the edges leave a 144 px column between them for the day, "@", and venue.
    logo(16,y+8,144,u.league,g.away.id,g.away.abbr);logo(320,y+8,144,u.league,g.home.id,g.home.abbr);
    text(228,y+62,"@",5); // the middle column holds only the "@": size 5 is 25 px wide, so x=228 centers it on 240
    // Up/down highlights a team's logo; select opens that team's page.
    if(u.selected==1||u.selected==2){int fx=u.selected==1?16:320;for(int b=6;b<=9;b++)c.drawRect(fx-b,y+8-b,144+2*b,144+2*b,0);}
    if(has){const std::string ar=clean(u.detail.awayRecord,8),hr=clean(u.detail.homeRecord,8);text(88-int(ar.size())*6,y+170,ar,2);text(392-int(hr.size())*6,y+170,hr,2);}
    std::string aa=clean(g.away.abbr,6),hh=clean(g.home.abbr,6);text(88-int(aa.size())*9,y+198,aa,3);text(392-int(hh.size())*9,y+198,hh,3);
    auto a=score(g,g.away),h=score(g,g.home);text(88-int(a.size())*21,y+238,a,7);text(392-int(h.size())*21,y+238,h,7);
    // The status sits between the scores, centered on that gap.
    {const int left=88+int(a.size())*21+8,right=392-int(h.size())*21-8,mid=(left+right)/2,width=std::max(60,right-left);
     const int64_t start=isoEpoch(g.start);const bool saved=g.state=="in"&&!fresh(u.snapshot,u.now,u.online,u.failed);
     // Stacked on the scores' centerline: the date, the status or kickoff time, then the venue.
     std::vector<std::pair<std::string,bool>> lines{{clean(dayLabel(start,u.now),width/12),true},{clean(g.state=="pre"?clockLabel(start):compactStatus(g.status),width/12),true}};
     if(saved)lines.push_back({"SAVED SCORE",false});
     {std::string rest=g.venue;for(int l=0;l<2&&!rest.empty();l++){std::string line,word;size_t p=0;
       while(p<=rest.size()){size_t q=rest.find(' ',p);word=rest.substr(p,q==std::string::npos?std::string::npos:q-p);std::string trial=line.empty()?word:line+" "+word;if(!line.empty()&&rowWidth(trial)>width)break;line=trial;p=q==std::string::npos?rest.size()+1:q+1;}
       rest=p>rest.size()?"":rest.substr(p);if(l==1&&!rest.empty())line=line+" "+rest;while(!line.empty()&&rowWidth(line)>width)line.pop_back();lines.push_back({line,false});}}
     int height=0;for(auto& ln:lines)height+=ln.second?26:18;int ty=y+266-height/2; // roomier lines; the venue in the bold row face
     for(auto& ln:lines){if(ln.second){text(mid-int(ln.first.size())*6,ty,ln.first,2);ty+=26;}else{rowStatus(mid,ty,ln.first,0,width);ty+=18;}}}
    int sy=y+308;if(has)statBlock(u,g,sy,776);else if(u.online)loadingArt(sy+40,u.league);
   }
  }else if(u.page==Page::Date){
   center(138,"PICK A GAME DAY",3);center(302,prettyDate(shiftDate(u.date,u.dateOffset)),4);
   center(405,"UP / DOWN: CHANGE DAY",2);center(451,"PRESS: SHOW GAMES",2);center(493,"BOOT: CANCEL",2);center(580,"UP TO 30 DAYS EITHER WAY",2);
  }else if(u.page==Page::Settings){
   const int up=u.dexOnBoard?56:0; // the tenth row takes the space above the title
   center(90-up,"LOCKER ROOM",3);row(140-up,"CONNECT / CHANGE WI-FI",u.selected==0);row(196-up,"REFRESH SAVED SCORES",u.selected==1);row(252-up,"SLEEP DISPLAY",u.selected==2);
   row(308-up,std::string("SPOKEN REPLIES: ")+(u.speak?"ON":"OFF"),u.selected==3);row(364-up,std::string("DARK MODE: ")+(u.dark?"ON":"OFF"),u.selected==4);
   row(420-up,std::string("SLEEP 11PM-6:30AM: ")+(u.nightSleep?"ON":"OFF"),u.selected==5);row(476-up,"VOICE: "+upperText(u.ttsVoice)+"  (PRESS TO HEAR)",u.selected==6);
   row(532-up,"BIBLE VERSION: "+upperText(u.bibleCode),u.selected==7);row(588-up,"CHECK FOR UPDATES  (v"+u.version+")",u.selected==8);
   if(u.dexOnBoard)row(644-up,std::string("POKEDEX: ")+(u.dexOn?"ON":"OFF"),u.selected==9);
   center(680,(u.battery>=0?"BATTERY "+std::to_string(u.battery)+"%  -  ":std::string())+(u.storage?"SCORES SAVED":"STORAGE ERROR"),2);center(724,u.clockValid?stamp(u.now):"CONNECT WI-FI TO SET CLOCK",2);
  }else if(u.page==Page::TextSize){ // three sizes across the top, a live sample of scripture beneath
   bold(12,22,"TEXT SIZE",2);c.drawFastHLine(12,46,456,0);
   for(int i=0;i<3;i++){const int x=12+i*154;const bool sel=u.textSize==i;c.fillRect(x,58,148,44,sel?0:1);c.drawRect(x,58,148,44,0);const int tw=int(strlen(READ_FACES[i].name))*12;text(x+(148-tw)/2,72,READ_FACES[i].name,2,sel?1:0);}
   small(12,116,"UP/DOWN TO CHANGE, PRESS WHEN DONE");
   {const int face=u.textSize<0?1:u.textSize>2?1:u.textSize;const ReadFace& f=READ_FACES[face];int y=142;
    bold(12,y,bibleRefLabel({43,3,16}),2);y+=28;
    std::vector<std::string> sample(15);for(const auto& v:bibleVerses(u.sample))sample.push_back(v); // verses 16-18 keep their real numbers
    const auto pages=paginateBible(sample,[face](const std::string& s){return readWidthFace(face,s);},456,40);
    if(!pages.empty())for(const auto& line:pages[0].lines){int x=12;if(y+f.line>740)break;
     for(const auto& s:line.segs){if(x>12)x+=readWidthFace(face," ");const int marker=s.verse?bibleMarkerWidth(s.verse):0;
      if(s.verse){c.setTextSize(1);c.setTextColor(0);c.setCursor(x,y+(f.line-14)/2);c.print(std::to_string(s.verse).c_str());}
      readFace(face,x+marker,y+(f.line-f.ascent-4)/2,s.text,0,468-x-marker);x+=marker+readWidthFace(face,s.text);}
     y+=f.line;}}
  }else if(u.page==Page::Characters){ // the list of cards
   bold(12,22,"BIBLE CHARACTERS",2);c.drawFastHLine(12,46,456,0);
   const int per=11,pages=std::max(1,(int(u.characters.size())+per-1)/per),page=std::min(u.selected/per,pages-1);
   {std::string pg=std::to_string(page+1)+"/"+std::to_string(pages);text(468-int(pg.size())*12,22,pg,2);}
   for(int i=page*per;i<(int)u.characters.size()&&i<(page+1)*per;i++)row(60+(i-page*per)*60,upperText(u.characters[i].name),u.selected==i);
   if(u.characters.empty())center(300,"NO CHARACTERS LOADED",2);
  }else if(u.page==Page::Character){ // one card: the plate, then who they were; up/down moves between cards, press opens their passage
   if(u.characterIndex<(int)u.characters.size()){const Character& ch=u.card;int y=12;
    if(u.scene.w>0&&!u.scene.bits.empty()){const int x=(480-u.scene.w)/2;c.drawBitmap(x,y,u.scene.bits.data(),u.scene.w,u.scene.h,0);c.drawRect(x-1,y-1,u.scene.w+2,u.scene.h+2,0);y+=u.scene.h+8;
     for(const auto& cl:wrapWidth(u.scene.caption,[&](const std::string& s){return smallWidth(s);},456,2)){small(12,y,cl,0,456);y+=16;} // what the picture shows
     if(!u.scene.credit.empty()){small(12,y,u.scene.credit);y+=18;}}
    y+=6;bold(12,y,upperText(ch.name),3,0,25);{std::string pg=std::to_string(u.characterIndex+1)+"/"+std::to_string(u.characters.size());text(468-int(pg.size())*12,y+4,pg,2);}y+=36;
    for(const auto& line:wrapWidth(ch.blurb,readWidth,456,8)){if(y>640)break;read(12,y,line);y+=READ_LINE;}y+=8;
    for(const auto& b:ch.bullets){if(y>660)break;c.fillRect(14,y+9,6,6,0);for(const auto& line:wrapWidth(b,readWidth,430,2)){read(30,y,line);y+=READ_LINE;}y+=4;}
    if(!ch.passages.empty())row(732,"READ "+upperText(ch.passages[0]),true);
   }
  }else if(u.page==Page::Pokedex){ // the list: number, name and sprite, twelve to a page, a rule between rows
   pokeball(24,34,12,0);bold(46,22,"POKEDEX",2);c.drawFastHLine(12,46,456,0);
   const int per=12,pages=std::max(1,(int(u.dex.size())+per-1)/per),page=std::min(u.selected/per,pages-1);
   {std::string pg=std::to_string(page+1)+"/"+std::to_string(pages);text(468-int(pg.size())*12,22,pg,2);}
   for(int i=page*per;i<(int)u.dex.size()&&i<(page+1)*per;i++){const int y=50+(i-page*per)*62,sel=u.selected==i,ink=sel?1:0;
    if(i+1<(page+1)*per&&i+1<(int)u.dex.size())c.drawFastHLine(12,y+61,456,0);if(sel)c.fillRect(74,y,394,61,0);
    int s=0;if(const uint8_t* icon=dexIcon(u.dexIcons,u.dex[i].n,s))c.drawBitmap(20,y+(61-s)/2,icon,s,s,0); // its Game Boy sprite first, never inverted: the highlight covers the name and number
    bold(86,y+23,upperText(u.dex[i].name),2,ink);const std::string num=dexNumber(u.dex[i].n);text(458-int(num.size())*12,y+23,num,2,ink);}
   if(u.dex.empty())center(300,"NO POKEDEX LOADED",2);
  }else if(u.page==Page::Pokemon){ // one card: artwork, name and types, the Red/Blue entry, matchups, catching, where to find it, evolutions
   const DexCard& d=u.dexCard;
   if(!d.valid())center(360,"CARD MISSING",3);
   else{
    if(u.dexArt.w>0&&!u.dexArt.bits.empty())c.drawBitmap((480-u.dexArt.w)/2,10,u.dexArt.bits.data(),u.dexArt.w,u.dexArt.h,0);
    bold(12,14,dexNumber(d.n),3);{std::string pg=std::to_string(u.dexIndex+1)+"/"+std::to_string(u.dex.size());text(468-int(pg.size())*12,18,pg,2);}
    int y=302;bold(12,y,upperText(d.name),4,0,12);
    {int x=468;for(int i=(int)d.types.size()-1;i>=0;i--){const std::string t=d.types[i];const int w=int(t.size())*12+16;x-=w;c.fillRoundRect(x,y+2,w,28,6,0);text(x+8,y+9,t,2,1);x-=6;}} // type pills, right-aligned
    y+=40;read(12,y,d.genus);{const std::string hw="HT "+d.ht+"   WT "+d.wt;text(468-int(hw.size())*12,y+6,hw,2,0,24);}
    y+=34;c.drawFastHLine(12,y,456,0);y+=8;
    for(const auto& line:wrapWidth(d.flavor,readWidth,456,4)){read(12,y,line);y+=READ_LINE;}
    // What a player can use: matchups on the Red/Blue chart, how hard it is to catch, where to find it, the evolution line.
    y=500;const int lx=12,vx=110;
    auto chips=[&](int cy,const std::vector<std::pair<std::string,int>>& items){ // small type chips; a 4x weakness is filled
     if(items.empty()){small(vx,cy+3,"NOTHING");return;}
     int x=vx;for(const auto& [t,m]:items){const std::string label=m>=4?t+" x4":t;const int w=smallWidth(label)+14;if(x+w>468)break;
      if(m>=4)c.fillRoundRect(x,cy,w,22,6,0);else c.drawRoundRect(x,cy,w,22,6,0);small(x+7,cy+3,label,m>=4?1:0);x+=w+6;}};
    small(lx,y+3,"WEAK TO");chips(y,d.weak);y+=30;
    {std::vector<std::pair<std::string,int>> st;for(const auto& t:d.strong)st.push_back({t,2});small(lx,y+3,"STRONG VS");chips(y,st);}y+=30;
    {small(lx,y+3,"CATCH");const int level=d.catchRate>=150?4:d.catchRate>=75?3:d.catchRate>=30?2:1; // a meter: four boxes for easy, one for very hard
     for(int i=0;i<4;i++){const int bx=vx+i*22;if(i<level)c.fillRect(bx,y+4,18,14,0);else c.drawRect(bx,y+4,18,14,0);}
     bold(vx+96,y+3,d.catchWord,2);
     if(!d.legend.empty()){const int w=int(d.legend.size())*12+16;c.fillRoundRect(468-w,y,w,24,6,0);text(468-w+8,y+5,d.legend,2,1);}}
    y+=32;small(lx,y,"FIND IT");
    for(const auto& line:wrapWidth(d.find,[&](const std::string& t){return smallWidth(t);},468-vx,3)){small(vx,y,line,0,468-vx);y+=17;}
    y=std::max(y+6,640);small(lx,y,"EVOLUTION");
    if(d.chain.empty())small(vx,y,"DOES NOT EVOLVE");
    else{ // each stage's sprites with how it is reached beneath, arrows between stages, the card's own Pokemon boxed
     struct Col{int n,w;std::string how;bool arrow;};std::vector<Col> cols;int total=0;
     for(size_t si=0;si<d.chain.size();si++)for(size_t k=0;k<d.chain[si].size();k++){const auto& [n,h]=d.chain[si][k];const int w=std::max(52,smallWidth(h)+6);cols.push_back({n,w,h,si>0&&k==0});total+=w+(si>0&&k==0?22:6);}
     int x=std::max(12,12+(456-total)/2);const int sy=y+20; // on its own line, centered across the card
     for(const auto& col:cols){if(col.arrow){text(x+4,sy+16,">",2);x+=22;}
      const int cx=x+col.w/2;int sz=0;if(const uint8_t* icon=dexIcon(u.dexIcons,col.n,sz))c.drawBitmap(cx-sz/2,sy,icon,sz,sz,0);
      if(col.n==d.n)c.drawRoundRect(cx-28,sy-2,56,52,6,0);
      if(!col.how.empty())small(cx-smallWidth(col.how)/2,sy+52,col.how);x+=col.w+6;}
    }
    row(740,"HEAR "+upperText(d.name),true); // the cry, then the entry read aloud
   }
  }else if(u.page==Page::Schedule){ // upcoming games only, soonest first, grouped by day; up/down pages
   std::vector<int> ids;for(size_t i=0;i<u.snapshot.games.size();i++)if(u.snapshot.games[i].state=="pre")ids.push_back(i);
   std::stable_sort(ids.begin(),ids.end(),[&](int a,int b){return isoEpoch(u.snapshot.games[a].start)<isoEpoch(u.snapshot.games[b].start);});
   struct Item{int pos;std::string header;};std::vector<Item> items;std::string lastDay;
   for(int id:ids){const std::string day=dayLabel(isoEpoch(u.snapshot.games[id].start),u.now);if(day!=lastDay){items.push_back({-1,day});lastDay=day;}items.push_back({id,""});}
   std::vector<int> pages{0};int used=0;const int top=60,avail=768-top;
   for(size_t i=0;i<items.size();i++){const int ih=items[i].pos<0?28:56,need=items[i].pos<0?84:56;if(used+need>avail){pages.push_back(i);used=0;}used+=ih;}
   const int page=std::min(u.listPage,(int)pages.size()-1);
   text(12,24,std::string("UPCOMING ")+leagues[u.league].name,2,0,24);{std::string pg=std::to_string(page+1)+"/"+std::to_string(pages.size());text(468-int(pg.size())*12,24,pg,2);}c.drawFastHLine(12,50,456,0);
   if(ids.empty()){center(360,"NO UPCOMING GAMES",3);center(420,u.online?"CHECKING THE SCHEDULE...":"CONNECT WI-FI FOR THE SCHEDULE",2);}
   else{int ry=top;const int last=page+1<(int)pages.size()?pages[page+1]:(int)items.size();
    for(int i=pages[page];i<last;i++){const auto& it=items[i];
     if(it.pos<0){std::string s=" "+it.header+" ";int w=int(s.size())*12;c.fillRect(16,ry+13,448,3,0);c.fillRect(240-w/2,ry+6,w+1,16,1);text(240-w/2,ry+6,s,2);text(240-w/2+1,ry+6,s,2);ry+=28;continue;}
     const Game& g=u.snapshot.games[it.pos];const bool beforeDivider=i+1<last&&items[i+1].pos<0;
     gameRow(ry,u.league,g,false,clockLabel(isoEpoch(g.start)),!beforeDivider);ry+=56;}}
  }else if(u.page==Page::Translation){ // the installed translations, each with a line parents can read
   bold(12,22,"BIBLE VERSION",2);c.drawFastHLine(12,46,456,0);int y=58;
   for(size_t i=0;i<u.translations.size()&&y+140<=740;i++){const Translation& t=u.translations[i];const bool sel=u.selected==(int)i;const int ink=sel?1:0;
    const auto lines=wrapWidth(t.blurb,readWidth,436,3);const int h=56+int(lines.size())*READ_LINE+(t.closest.empty()?0:20)+24;
    c.fillRect(12,y,456,h,sel?0:1);c.drawRect(12,y,456,h,0);
    bold(22,y+12,upperText(t.name)+(t.code==u.bibleCode?"  (CURRENT)":""),2,ink,34);int ly=y+40;for(const auto& line:lines){read(22,ly,line,ink,436);ly+=READ_LINE;}
    if(!t.closest.empty()){bold(22,ly+4,"CLOSEST TO: "+upperText(t.closest),2,ink,36);ly+=20;} // the familiar translations it reads like
    rowStatus(22+rowWidth(t.license)/2,ly+6,t.license,ink,436);y+=h+10;} // license in the bold caption face
   if(u.translations.empty())center(300,"NO TRANSLATIONS FOUND",2);
  }else if(u.page==Page::Devotional){ // a column that scrolls with the rocker: picture, verse, title, truth, three bullets, do it today, prayer, buttons
   const Devotional& d=u.devotional;
   if(!d.valid){center(300,"TODAY'S DEVOTIONAL",3);center(380,u.devotionalLoading?"WRITING IT NOW...":u.online?"COMING AT THE NEXT CHECK":"CONNECT WI-FI TO GET IT",2);center(420,"PRESS BOOT TO GO BACK",2);}
   else{
    const DevoLayout L=devotionalLayout(u);const int off=L.offsetFor(u.selected),btn=u.selected-L.scrolls;int y=12-off;
    if(u.dayScene.w>0&&!u.dayScene.bits.empty()){ // the day's picture, full size, with its caption
     const int x=(480-u.dayScene.w)/2;c.drawBitmap(x,y,u.dayScene.bits.data(),u.dayScene.w,u.dayScene.h,0);c.drawRect(x-1,y-1,u.dayScene.w+2,u.dayScene.h+2,0);y+=u.dayScene.h+10;
     for(const auto& cl:wrapWidth(u.dayScene.caption,smallTextWidth,456,2)){small(12,y,cl,0,456);y+=16;}y+=10;
    }
    bold(12,y+8,bibleRefLabel(d.ref),2);y+=34;
    for(const auto& line:wrapWidth(d.verse,readWidth,456,4)){read(12,y,line);y+=READ_LINE;}
    y+=10;c.drawFastHLine(16,y,448,0);y+=18;bold(12,y,upperText(d.title),3,0,25);y+=42;
    auto section=[&](const char* head,const std::string& body,int maxLines){bold(12,y,head,2);y+=26;for(const auto& line:wrapWidth(body,readWidth,456,maxLines)){read(12,y,line);y+=READ_LINE;}y+=22;};
    section("TRUTH",d.truth,3);
    for(const auto& p:d.points){c.fillRect(14,y+9,6,6,0);for(const auto& line:wrapWidth(p,readWidth,430,2)){read(30,y,line);y+=READ_LINE;}y+=8;}
    y+=14;section("DO IT TODAY",d.apply,4);section("PRAY",d.prayer,4);
    // Three buttons at the end of the column: read it aloud, open the Bible, done.
    const char* labels[]={u.speaking==1?"LOADING...":u.speaking==2?"STOP":"READ ALOUD","BIBLE","DONE"};const int by=L.buttonsY-off;
    for(int i=0;i<3;i++){const int x=12+i*154,w=148;const bool sel=btn==i;c.fillRect(x,by,w,48,sel?0:1);c.drawRect(x,by,w,48,0);const int tw=int(strlen(labels[i]))*12;text(x+(w-tw)/2,by+16,labels[i],2,sel?1:0);}
    if(L.height>800){ // scrollbar on the right edge: the thumb shows how much of the column is on the panel
     c.drawFastVLine(477,4,792,0);const int th=std::max(24,792*800/L.height),ty=4+(792-th)*off/(L.height-800);c.fillRect(475,ty,5,th,0);}
   }
  }else if(u.page==Page::Update){ // over-the-air update: a status line, then what to do
   center(150,"UPDATE",4);{int y=300;for(const auto& line:wrapLines(u.updateNote,30,5)){center(y,line,2);y+=36;}}
   center(560,"INSTALLED: v"+u.version,2);
  }else if(u.page==Page::Wifi){
   // Three screens, each headed by a black band naming its step, so a change is obvious from across the room.
   auto band=[&](int y,int h,const std::string& s,int size){c.fillRect(12,y,456,h,0);const std::string t=clean(s,440/(6*size));text((480-int(t.size())*6*size)/2,y+(h-8*size)/2,t,size,1);};
   // The panel's font has no emoji, so the fun comes from drawn icons: camera, phone, hourglass, check, Wi-Fi arcs, sparkles.
   auto camera=[&](int x,int y,int ink){c.fillRoundRect(x,y+8,40,26,5,ink);c.fillRect(x+12,y+2,16,8,ink);c.fillCircle(x+20,y+21,9,!ink);c.fillCircle(x+20,y+21,5,ink);c.fillRect(x+31,y+12,5,3,!ink);};
   auto phone=[&](int x,int y,int ink){c.fillRoundRect(x,y,22,40,4,ink);c.fillRect(x+3,y+5,16,27,!ink);c.fillCircle(x+11,y+36,2,!ink);};
   auto hourglass=[&](int x,int y,int ink){c.fillTriangle(x,y+3,x+24,y+3,x+12,y+15,ink);c.fillTriangle(x,y+27,x+24,y+27,x+12,y+15,ink);c.fillRect(x-2,y,28,3,ink);c.fillRect(x-2,y+27,28,3,ink);c.fillRect(x+6,y+6,12,3,!ink);};
   auto check=[&](int x,int y,int ink){for(int o=0;o<7;o++){c.drawLine(x,y+16+o,x+12,y+28+o,ink);c.drawLine(x+12,y+28+o,x+36,y+4+o,ink);}};
   auto sparkle=[&](int x,int y,int r,int ink){const int w=std::max(2,r/4);c.fillTriangle(x,y-r,x-w,y,x+w,y,ink);c.fillTriangle(x,y+r,x-w,y,x+w,y,ink);c.fillTriangle(x-r,y,x,y-w,x,y+w,ink);c.fillTriangle(x+r,y,x,y-w,x,y+w,ink);};
   // Three numbered circles across the top of every setup screen: done ones ticked, the current one filled, so the move from step to step is visible at a glance.
   auto steps=[&](int cur){for(int i=1;i<=3;i++){const int cx=140+(i-1)*100,cy=40;if(i<3)c.fillRect(cx+20,cy-2,60,4,0);
     if(i<cur){c.fillCircle(cx,cy,19,0);for(int o=0;o<4;o++){c.drawLine(cx-9,cy+o,cx-3,cy+6+o,1);c.drawLine(cx-3,cy+6+o,cx+10,cy-7+o,1);}}
     else if(i==cur){c.fillCircle(cx,cy,19,0);text(cx-6,cy-8,std::to_string(i),2,1);}
     else{c.fillCircle(cx,cy,19,1);c.drawCircle(cx,cy,19,0);c.drawCircle(cx,cy,18,0);text(cx-6,cy-8,std::to_string(i),2,0);}}};
   if(u.online&&(!u.ap||u.joined)){steps(3);band(72,50,"ALL SET",3);check(40,80,1);check(404,80,1);
    center(285,"CONNECTED!",4);sparkle(70,300,20,0);sparkle(410,300,20,0);sparkle(44,250,9,0);sparkle(436,352,9,0);sparkle(100,352,7,0);sparkle(380,250,7,0);
    center(377,u.clockValid?"POCKLE IS ONLINE":"SETTING THE CLOCK...",2);center(457,u.ap?"TAP FINISH ON YOUR PHONE":"PRESS BOOT TO GO BACK",2);if(u.ap)center(491,"OR PRESS BOOT TO START",2);}
   else if(u.ap&&u.apClients>0){ // a phone is on the hotspot: a second code opens the setup page (a phone joined by camera does not show the sign-in sheet on its own)
    steps(2);band(72,50,"PHONE CONNECTED",3);check(36,80,1);check(408,80,1);
    center(136,"YOUR PHONE IS ON POCKLE",2);center(164,"NOW SCAN THIS NEW CODE TO OPEN",2);center(192,"THE SETUP PAGE IN SAFARI",2);
    const int side=qr(226,SETUP_URL,300);int y=226+(side?side:0)+26;
    if(side){const int x0=(480-side)/2;for(int b=10;b<14;b++)c.drawRect(x0-b,226-b,side+2*b,side+2*b,0);}else{center(290,"QR CODE UNAVAILABLE",2);y=340;}
    wifiGlyph(60,y+32,0);center(y,"THEN TAP YOUR HOME WI-FI",2);center(y+28,"AND TYPE ITS PASSWORD",2);
    center(y+74,"OR VISIT setup.pockle.kids",2);center(y+102,"OR OPEN SETTINGS > WI-FI",2);smallCenter(240,678,"THE PAGE IS ALSO AT http://192.168.4.1");}
   else if(u.ap){ // the QR code joins the board's hotspot in one scan; the name and password stay below it for phones without a camera shortcut
    steps(1);band(72,50,"SCAN TO CONNECT",3);camera(44,78,1);phone(412,77,1);center(136,"SCAN THIS CODE WITH YOUR PHONE'S",2);center(164,"CAMERA, THEN TAP JOIN",2);
    const int side=qr(198,wifiJoinText(u.apName,u.apPass),300);int y=198+(side?side:0)+24;
    if(!side){center(260,"QR CODE UNAVAILABLE",2);y=310;}
    hourglass(26,y-1,0);center(y,"WHEN YOUR PHONE JOINS, POCKLE",2);center(y+28,"CHIMES AND SHOWS STEP 2 HERE",2);
    center(y+72,"NO CAMERA? JOIN "+u.apName,2);center(y+100,"PASSWORD: "+u.apPass,2);}
   else {center(132,"WI-FI SETUP",3);center(290,"SETUP CLOSED",4);center(398,"PRESS TO START WI-FI SETUP",2);}
   center(696,u.notice,1);if(!(u.online&&(!u.ap||u.joined)))center(716,"USE A 2.4 GHz NETWORK",2);
  }else if(u.page==Page::Launcher){ // two doors: the verse of the day and the latest scores
   auto bar=[&](int y,const char* label,bool sel){c.fillRect(12,y,456,40,sel?0:1);c.drawRect(12,y,456,40,0);if(sel)text(24,y+12,">",2,1);text(sel?48:24,y+12,label,2,sel?1:0);text(468-12-6*12,y+12,"OPEN >",2,sel?1:0);};
   const int o=u.wifiPrompt?LAUNCH_WIFI_H:0; // everything below the banner moves down by its height
   if(u.wifiPrompt){ // offline: Wi-Fi setup is one press away, across the very top
    const bool sel=u.selected==LAUNCH_WIFI;const int y=4,ink=sel?1:0;c.fillRect(12,y,456,60,sel?0:1);c.drawRect(12,y,456,60,0);c.drawRect(13,y+1,454,58,0);
    wifiGlyph(52,y+40,ink);text(96,y+18,"CONNECT TO WI-FI",3,ink);text(426,y+18,">",3,ink);}
   { // weather strip (selection 0): glyph, temperature and condition; press opens the forecast
    const bool sel=u.selected==LAUNCH_WEATHER;const int ink=sel?1:0;if(sel)c.fillRect(12,o+4,456,36,0);
    if(u.weather.valid){const Weather& w=u.weather;weatherGlyph(16,o+8,weatherIcon(w.code,w.day),1,ink);
     const std::string t=std::to_string(w.temp);text(54,o+16,t,2,ink);const int dx=54+int(t.size())*12+3;c.drawCircle(dx,o+18,2,ink);c.drawCircle(dx,o+18,1,ink);
     text(dx+12,o+16,weatherWord(w.code),2,ink,14); // the same pixel size as the battery figure
    }else text(16,o+16,u.online?"WEATHER LOADING...":"WEATHER: CONNECT WI-FI",2,ink);
    if(u.battery>=0){ // battery on the far right: percentage, then a cell outline filled to the level; the clock sits before it
     const std::string pct=std::to_string(u.battery)+"%";const int bx=468-8-30,px=bx-8-int(pct.size())*12;text(px,o+16,pct,2,ink);
     if(u.clockValid){const std::string t=clockLabel(u.now);text(px-18-int(t.size())*12,o+16,t,2,ink);}
     c.drawRect(bx,o+15,27,16,ink);c.fillRect(bx+27,o+19,3,8,ink);const int fill=(23*std::min(100,u.battery)+50)/100;if(fill>0)c.fillRect(bx+2,o+17,fill,12,ink);
    }
    c.drawFastHLine(16,o+46,448,0); // rule between the weather and the verse
   }
   { // Bible row (selection 1): the reference on the left, OPEN BIBLE on the right, the verse beneath
    const bool sel=u.selected==LAUNCH_BIBLE;const int ink=sel?1:0;if(sel)c.fillRect(12,o+54,456,36,0);
    std::string ref=u.votd.valid()?bibleRefLabel(u.votd):"BIBLE";
    if(ref.size()>22&&u.votd.valid())ref=upperText(bibleBooks[u.votd.book-1].abbr)+" "+std::to_string(u.votd.chapter)+":"+std::to_string(u.votd.verse); // long book names use the abbreviation here
    bold(20,o+64,ref,2,ink,22);text(468-8-12*12,o+64,"DEVOTIONAL >",2,ink); // the reference at the same size as the label, bold
    if(u.votd.valid()){int y=o+98;for(const auto& line:launcherVerseLines(u)){read(12,y+1,line);y+=READ_LINE;}}
    else read(12,o+98,"Bible files missing: run tools/upload_bible.sh");
   }
   tabStrip(launcherSportsBar(u),u.tab,u.selected>=LAUNCH_TAB0?u.selected-LAUNCH_TAB0:-1,u.now); // press a tab to open its scoreboard
   if(u.tab==0)recentList(u,launcherScoresTop(u),-1);else leaguePage(u);
   if(!u.dex.empty()){ // the Pokedex door along the bottom
    const bool sel=u.selected==LAUNCH_POKEDEX;const int y=740,ink=sel?1:0;c.fillRect(12,y,456,40,sel?0:1);c.drawRect(12,y,456,40,0);
    pokeball(36,y+20,13,ink);bold(60,y+12,"POKEDEX",2,ink);text(468-12-6*12,y+12,"OPEN >",2,ink);}
   if(!u.online)small(380,u.dex.empty()?776:784,"WI-FI OFF");
  }else if(u.page==Page::Weather){ // now, then seven days
   const Weather& w=u.weather;text(12,24,"WEATHER",2);if(!w.city.empty())text(468-int(std::min<size_t>(w.city.size(),20))*12,24,upperText(w.city),2,0,20);c.drawFastHLine(12,50,456,0);
   if(!w.valid){center(360,"NO WEATHER YET",3);center(420,u.online?"FETCHING THE FORECAST...":"CONNECT WI-FI FOR WEATHER",2);}
   else{
    weatherGlyph(20,66,weatherIcon(w.code,w.day),3);const std::string t=std::to_string(w.temp);c.setTextSize(7);c.setTextColor(0);c.setCursor(128,76);c.print(t.c_str());c.drawCircle(128+int(t.size())*42+8,84,6,0);c.drawCircle(128+int(t.size())*42+8,84,5,0);
    text(128,138,weatherWord(w.code),2,0,24);small(128,162,"HIGH "+std::to_string(w.high)+"   LOW "+std::to_string(w.low)+"   RAIN "+std::to_string(w.rain)+"%");
    int y=196;c.drawFastHLine(12,y-6,456,0);
    for(size_t i=0;i<w.days.size()&&i<7;i++){const WeatherDay& d=w.days[i];
     text(12,y+22,weatherDayName(d.date,i),2,0,9);weatherGlyph(118,y+2,weatherIcon(d.code,true),2);text(188,y+12,weatherWord(d.code),2,0,13);text(188,y+38,"RAIN "+std::to_string(d.rain)+"%",2);
     const std::string hi=std::to_string(d.high),lo=std::to_string(d.low);text(468-int(lo.size())*12,y+28,lo,2);text(468-int(lo.size())*12-18-int(hi.size())*18,y+20,hi,3);
     y+=78;if(i+1<w.days.size()&&i<6)c.drawFastHLine(12,y-8,456,0);}
    small(12,776,"UPDATED "+clockLabel(w.fetched));
   }
  }else if(u.page==Page::BibleHome){ // the Bible's own home: resume, today's verse, or browse
   center(56,"BIBLE",3);{std::string sub="BEREAN STANDARD BIBLE";for(const auto& t:u.translations)if(t.code==u.bibleCode)sub=upperText(t.name);center(92,sub,2);} // the translation name, readable at a glance
   const BibleView& b=u.bible;std::string cont="CONTINUE "+bibleRefLabel({b.book,b.chapter,0});if(b.pages.size()>1)cont+="  "+std::to_string(std::min(b.page,(int)b.pages.size()-1)+1)+"/"+std::to_string(b.pages.size());
   { // Today's devotional first, with its verse inside the box (the verse of the day is the devotional's opening)
    const bool sel=u.selected==0;const int ink=sel?1:0;const auto lines=u.votd.valid()?wrapWidth(u.votdText,readWidth,436,7):std::vector<std::string>{};const int h=70+int(std::max<size_t>(1,lines.size()))*READ_LINE; // wrapped for the box's inner width
    c.fillRect(12,140,456,h,sel?0:1);c.drawRect(12,140,456,h,0);if(sel)text(22,158,">",2,1);text(sel?46:22,158,"TODAY'S DEVOTIONAL",2,ink);
    if(u.votd.valid()){bold(22,184,bibleRefLabel(u.votd),2,ink);int y=210;for(const auto& line:lines){read(22,y,line,ink,436);y+=READ_LINE;}}
    else read(22,210,"The Bible files are missing",ink);
    row(140+h+16,cont,u.selected==1);row(140+h+76,"BOOKS OF THE BIBLE",u.selected==2);row(140+h+136,"BIBLE CHARACTERS",u.selected==3);
    // Settings section: the translation and the reader's text size.
    const int sy=140+h+210;{std::string s=" SETTINGS ";int w=int(s.size())*12;c.fillRect(16,sy+13,448,3,0);c.fillRect(240-w/2,sy+6,w+1,16,1);text(240-w/2,sy+6,s,2);text(240-w/2+1,sy+6,s,2);}
    std::string ver=upperText(u.bibleCode);for(const auto& t:u.translations)if(t.code==u.bibleCode)ver=upperText(t.shortName.empty()?t.code:t.shortName);
    row(sy+40,"BIBLE VERSION: "+ver,u.selected==4);row(sy+100,std::string("TEXT SIZE: ")+READ_FACES[u.textSize<0?1:u.textSize>2?1:u.textSize].name,u.selected==5);
   }
  }else if(u.page==Page::Bible){ // the reader: chapter title and page counter, then flowing verses
   const BibleView& b=u.bible;const int pages=std::max(1,(int)b.pages.size()),page=std::min(b.page,pages-1);
   const char* hint=u.readPaused?"PRESS TO RESUME":u.speaking==2?"PRESS TO PAUSE":u.speaking==1?"LOADING...":nullptr; // a reading in progress takes the header's right side
   text(12,24,bibleRefLabel({b.book,b.chapter,0}),2,0,hint?22:24);
   if(hint){const int w=int(strlen(hint))*12+12;c.fillRect(468-w,18,w,26,0);text(468-w+6,24,hint,2,1);}
   else{{std::string code=upperText(u.bibleCode);text(468-12*int(code.size())-12*int(std::to_string(pages).size()+std::to_string(std::min(b.page,pages-1)+1).size()+1)-16,24,code,2);}std::string pg=std::to_string(page+1)+"/"+std::to_string(pages);text(468-int(pg.size())*12,24,pg,2);c.drawFastHLine(12,50,456,0);}
   if(b.pages.empty()){center(360,"NO BIBLE FILES",3);center(420,"RUN TOOLS/UPLOAD_BIBLE.SH",2);}
   else{const int face=u.textSize;const ReadFace& f=READ_FACES[face<0?1:face>2?1:face];int y=60;
    for(const auto& line:b.pages[page].lines){int x=12;
     for(const auto& s:line.segs){if(x>12)x+=readWidthFace(face," ");
      const bool hl=b.verse>0&&s.of==b.verse;const int marker=s.verse?bibleMarkerWidth(s.verse):0,w=marker+readWidthFace(face,s.text);
      if(hl)c.fillRect(x-2,y,w+4,f.line,0);
      if(s.verse){c.setTextSize(1);c.setTextColor(hl?1:0);c.setCursor(x,y+(f.line-14)/2);c.print(std::to_string(s.verse).c_str());}
      readFace(face,x+marker,y+(f.line-f.ascent-4)/2,s.text,hl?1:0,468-x-marker);x+=w;}
     y+=f.line;}
   }
  }else if(u.page==Page::BibleBooks){ // Old Testament in two columns, New Testament in the third, 26 px rows
   bold(12,22,"BOOKS OF THE BIBLE",2);
   bold(12,56,"OLD TESTAMENT",2);bold(320,56,"NEW TESTAMENT",2);c.drawFastHLine(12,76,296,0);c.drawFastHLine(320,76,148,0);c.drawFastVLine(314,52,736,0);
   for(int i=0;i<BIBLE_BOOKS;i++){const int col=i<20?0:i<39?1:2,rowi=i<20?i:i<39?i-20:i-39,x=12+col*152,y=82+rowi*26;const bool sel=u.bible.pick==i;
    std::string name=bibleBooks[i].name;if(readWidth(name)>138){size_t t=name.find("Thessalonians");if(t!=std::string::npos)name=name.substr(0,t)+"Thess.";else if(name=="Song of Solomon")name="Song of Sol.";}
    if(sel)c.fillRect(x,y,col==2?148:148,26,0);read(x+6,y+2,name,sel?1:0,138);}
  }else if(u.page==Page::BibleChapters){ // chapter grid for the picked book
   const BibleBook& bk=bibleBooks[std::max(1,std::min(BIBLE_BOOKS,u.bible.pickBook))-1];std::string t=bk.name;for(auto& ch:t)ch=toupper((unsigned char)ch);
   text(12,24,t,2,0,20);text(468-8*12,24,"CHAPTERS",2);c.drawFastHLine(12,50,456,0);
   for(int i=0;i<bk.chapters;i++){const int x=12+(i%10)*45,y=60+(i/10)*40;const bool sel=u.bible.pick==i;
    if(sel)c.fillRect(x,y,45,40,0);const std::string n=std::to_string(i+1);text(x+(45-int(n.size())*12)/2,y+12,n,2,sel?1:0);}
  }else if(u.page==Page::Standings){
   standingsPage(u);
  }else if(u.page==Page::Voice){
   if(u.voice==VoiceState::Listening){
    center(150,"LISTENING",4);c.fillRoundRect(214,230,52,90,26,0);c.fillRect(230,330,20,30,0);c.fillRect(200,360,80,8,0);
    center(410,"ASK ABOUT A TEAM,",2);center(446,"A SCORE, OR A LEAGUE",2);center(530,"LET GO OF THE ROCKER",2);center(566,"WHEN YOU ARE DONE",2);
   }else if(u.voice==VoiceState::Thinking){
    center(150,"THINKING",4);if(u.voiceNote.empty())center(300,"ONE MOMENT...",2);else center(300,u.voiceNote,2);
   }else if(u.voice==VoiceState::Answer){
    int y=28;text(20,y,"YOU ASKED",2);y+=26;
    for(const auto& line:wrapWidth(u.voiceHeard,readWidth,440,3)){read(20,y,line,0,440);y+=READ_LINE;} // the question in the reading font
    y+=8;c.drawFastHLine(16,y,448,0);y+=16;
    for(const auto& line:wrapLines(u.voiceAnswer,36,10)){text(20,y,line,2,0,36);y+=24;}
    if(!u.voiceTeamId.empty()||u.voiceLeague>=0){
     std::string target=!u.voiceTeamId.empty()?u.voiceTeamName:std::string(leagues[u.voiceLeague].name);
     row(560,"OPEN "+target,true); // press opens the page the question was about
    }
   }else{
    center(150,"VOICE",4);{int y=300;for(const auto& line:wrapLines(u.voiceNote,30,4)){center(y,line,2);y+=36;}}
    center(520,u.voice==VoiceState::Error?"PRESS BOOT TO GO BACK":"RELEASE TO GO BACK",2);
   }
  }
  // The scoreboard uses the full height; other pages keep the control hints.
  if(u.page!=Page::Games&&u.page!=Page::Detail&&u.page!=Page::Home&&u.page!=Page::Standings&&u.page!=Page::Bible&&u.page!=Page::Launcher&&u.page!=Page::Weather&&u.page!=Page::Voice&&u.page!=Page::Devotional&&u.page!=Page::BibleBooks&&u.page!=Page::BibleHome&&u.page!=Page::Translation&&u.page!=Page::Schedule&&u.page!=Page::Character&&u.page!=Page::Pokemon&&u.page!=Page::Pokedex&&u.page!=Page::Wifi){c.drawFastHLine(12,746,456,0);center(757,"UP/DOWN MOVE   PRESS SELECT",2);center(777,"BOOT BACK   HOLD ROCKER: VOICE   PWR OR HOLD BOOT: SLEEP",1);}
 }
};
}
