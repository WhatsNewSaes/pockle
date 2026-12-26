#include <cassert>
#include <fstream>
#include <iostream>
#include "ScoreJson.h"
#include "Voice.h"
#include "Pokedex.h"
#include "Weather.h"
#include "Devotional.h"
using namespace retro;
int main(){
 setenv("TZ","EST5EDT,M3.2.0,M11.1.0",1);tzset();
 Button b;assert(b.update(true,0,true)==ButtonEvent::None);assert(b.update(true,31,true)==ButtonEvent::None);assert(b.update(false,100,true)==ButtonEvent::None);assert(b.update(false,131,true)==ButtonEvent::Click);
 Button hold;hold.update(true,0,true);hold.update(true,31,true);assert(hold.update(true,732,true)==ButtonEvent::Hold);assert(hold.update(true,800,true)==ButtonEvent::None);hold.update(false,850,true);assert(hold.update(false,881,true)==ButtonEvent::ReleaseHold);
 Button bounce;bounce.update(true,0);bounce.update(false,10);assert(bounce.update(false,50)==ButtonEvent::None);
 assert(wifiJoinText("Pockle-734C","play12345678")=="WIFI:T:WPA;S:Pockle-734C;P:play12345678;;");assert(wifiJoinText("a;b","c:d")=="WIFI:T:WPA;S:a\\;b;P:c\\:d;;");assert(wifiJoinText("open","")=="WIFI:T:nopass;S:open;P:;;");
 assert(shiftDate("20260308",1)=="20260309");assert(shiftDate("20261101",1)=="20261102");assert(shiftDate("20261231",1)=="20270101");assert(!validDate("20260230"));assert(localDate(isoEpoch("2026-09-30T01:00Z"))=="20260929");
 std::ifstream file("tests/fixtures/cfb.json");JsonDocument d,filter;makeScoreFilter(filter);auto error=deserializeJson(d,file,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30));if(error){std::cerr<<error.c_str()<<"\n";return 1;};Snapshot s;assert(decodeScores(d,3,"20260926",1790460000,s));assert(!s.games.empty());assert(!s.games[0].home.conf.empty());
 for(auto& g:s.games)assert(localDate(isoEpoch(g.start))=="20260926");
 JsonDocument cache;encodeCache(s,cache);Snapshot restored;assert(decodeCache(cache,restored));assert(restored.updated==s.updated);assert(restored.games.size()==s.games.size());assert(restored.games[0].home.id==s.games[0].home.id);
 Snapshot sentinel=s;JsonDocument bad;bad["error"]="unavailable";assert(!decodeScores(bad,3,"20260926",1790460000,sentinel));assert(sentinel.updated==s.updated);assert(sentinel.games.size()==s.games.size());
 JsonDocument empty;empty["events"].to<JsonArray>();assert(decodeScores(empty,0,"20260926",1790460000,sentinel));assert(sentinel.games.empty());
 assert(!fresh(s,s.updated+1,false,false));assert(!fresh(s,s.updated+1,true,true));assert(fresh(s,s.updated+60,true,false));assert(!fresh(s,s.updated+180,true,false));assert(!fresh(s,s.updated-1,true,false));
 Game game;game.state="pre";Team team;team.score="0";assert(score(game,team)=="--");game.state="in";assert(score(game,team)=="0");team.score="";assert(score(game,team)=="--");
 for(int i=0;i<4;i++){const char* files[]={"mlb","nfl","nba","cfb"};const char* dates[]={"20260929","20260927","20250401","20260926"};std::ifstream feed(std::string("tests/fixtures/")+files[i]+".json");JsonDocument parsed;assert(!deserializeJson(parsed,feed,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30)));Snapshot snap;assert(decodeScores(parsed,i,dates[i],1790460000,snap));}
 // Recent-games feed: a window keeps earlier days, merges sort newest first, replace a refetched day, dedupe moved games, prune the window, and track coverage.
 {std::ifstream f("tests/fixtures/nfl.json");JsonDocument parsed;assert(!deserializeJson(parsed,f,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30)));
  Snapshot exact,window;assert(decodeScores(parsed,1,"20260929",1790460000,exact));assert(exact.games.empty());
  assert(decodeScores(parsed,1,"20260929",1790460000,window,"20260915"));assert(window.games.size()==2);assert(!decodeScores(parsed,1,"20260929",1790460000,window,"20261001"));
  Snapshot feed;feed.league=1;mergeFeed(feed,window,"20260927","20260915","20260929",14);assert(feed.games.size()==2&&feed.span==14&&feed.date=="20260929");
  assert(covers(feed,"20260927")&&!covers(feed,"20260929"));
  Snapshot today;today.updated=1790470000;Game g;g.id="later";g.start="2026-09-29T23:15Z";g.state="in";g.status="3rd Qtr";g.away={"1","A","AAA","7"};g.home={"2","B","BBB","3"};today.games.push_back(g);
  Game moved=window.games[0];moved.start="2026-09-29T20:00Z";today.games.push_back(moved);
  mergeFeed(feed,today,"20260929","20260915","20260929",14);assert(feed.games.size()==3);assert(feed.games[0].id=="later");assert(feed.games[1].id==moved.id&&gameDate(feed.games[1])=="20260929");assert(feed.updated==1790470000);
  for(size_t i=1;i<feed.games.size();i++)assert(isoEpoch(feed.games[i-1].start)>=isoEpoch(feed.games[i].start));
  {Snapshot copy=feed;Game ahead;ahead.id="ahead";ahead.start="2026-10-04T17:00Z";ahead.state="pre";Snapshot up;up.games.push_back(ahead);mergeUpcoming(copy,up,"20260929",14,1790470000);assert(copy.games.size()==4&&copy.games[0].id=="ahead");
   Snapshot again;again.games.push_back(g);mergeFeed(copy,again,"20260929","20260915","20260929",14);assert(copy.games.size()==3&&copy.games[0].id=="ahead");} // a day's merge keeps the schedule ahead (the moved game was not in this day's fetch, so it goes)
  auto missing=feedMissing(feed,"20260915","20260929");assert(missing[0]=="20260929");assert(missing.size()==4&&missing[1]=="20260928"&&missing[2]=="20260926");assert(feedHasGaps(feed,"20260915","20260929"));
  Snapshot none;mergeFeed(feed,none,"20260928","20260915","20260929",14);assert(feed.games.size()==3&&covers(feed,"20260928"));assert(feedMissing(feed,"20260915","20260929")[1]=="20260926");
  assert(dayLabel(isoEpoch(feed.games[0].start),isoEpoch("2026-09-29T12:00Z"))=="TODAY");assert(dayLabel(isoEpoch(feed.games[2].start),isoEpoch("2026-09-29T12:00Z"))=="SUN 9/27");assert(compactStatus("10:23 - 3rd")=="10:23 3RD");assert(clockLabel(isoEpoch("2026-09-30T00:15Z"))=="8:15 PM");
  JsonDocument c;encodeCache(feed,c);Snapshot back;assert(decodeCache(c,back));assert(back.span==14&&back.covered.size()==feed.covered.size()&&back.games.size()==3);
  mergeFeed(feed,none,"20261101","20261018","20261101",14);assert(feed.games.empty()&&feed.covered.empty());} // today is never final
 // A board that sees Sunday's games before or during play and is then off for days must ask for that Sunday again.
 {auto game=[](const char* id,const char* start,const char* state){Game g;g.id=id;g.start=start;g.state=state;g.week=15;g.seasonType=2;g.away={"1","A","AAA","7"};g.home={"2","B","BBB","3"};return g;};
  auto has=[](const std::vector<std::string>& v,const char* d){return std::find(v.begin(),v.end(),d)!=v.end();};
  Snapshot feed;feed.league=1;Snapshot sun;sun.updated=1797800000;sun.games={game("a","2026-12-20T18:00Z","pre"),game("b","2026-12-20T21:25Z","pre")};
  mergeFeed(feed,sun,"20261220","20261122","20261220",28);assert(!covers(feed,"20261220")); // today is never final
  assert(has(feedMissing(feed,"20261124","20261222"),"20261220")&&feedHasGaps(feed,"20261124","20261222"));
  sun.games[0].state=sun.games[1].state="post";mergeFeed(feed,sun,"20261220","20261124","20261222",28);
  assert(covers(feed,"20261220")&&currentWeek(feed)==16&&!has(feedMissing(feed,"20261124","20261222"),"20261220"));
  // Yesterday's late game: asked again each cycle, but not a gap that calls for back-to-back fetches.
  Snapshot late;late.league=1;Snapshot sat;sat.updated=1797800000;sat.games={game("c","2026-12-20T01:20Z","in")};for(int d=1;d<=3;d++)late.covered.push_back(shiftDate("20261219",-d));
  mergeFeed(late,sat,"20261219","20261216","20261220",4);assert(!covers(late,"20261219")&&!feedHasGaps(late,"20261216","20261220")&&feedMissing(late,"20261216","20261220")[1]=="20261219");
  // A game that never finishes stops being asked for two days on.
  mergeFeed(late,sat,"20261219","20261217","20261221",4);assert(covers(late,"20261219"));
  // Caches from older firmware listed half-played days as covered: the games stay, every day is asked for once more.
  JsonDocument c;encodeCache(feed,c);Snapshot back;assert(decodeCache(c,back)&&back.covered.size()==feed.covered.size());
  c.remove("final");assert(decodeCache(c,back)&&back.covered.empty()&&back.games.size()==2);}
 // Week numbers and season type survive decoding and the cache; only football leagues label weeks.
 {std::ifstream f("tests/fixtures/nfl-week.json");JsonDocument parsed;assert(!deserializeJson(parsed,f,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30)));
  Snapshot s;assert(decodeScores(parsed,1,"20260925",1790460000,s,"20260901"));assert(!s.games.empty()&&s.games[0].week==3&&s.games[0].seasonType==2);
  assert(weekLabel(1,s.games[0])=="WEEK 3");assert(weekLabel(0,s.games[0]).empty());Game post=s.games[0];post.seasonType=3;post.week=5;assert(weekLabel(1,post)=="SUPER BOWL");post.week=0;assert(weekLabel(1,post).empty());
  JsonDocument c;encodeCache(s,c);Snapshot back;assert(decodeCache(c,back));assert(back.games[0].week==3&&back.games[0].seasonType==2);}
 // The postseason: rounds follow the regular season, the schedule ahead asks for them, unknown matchups stay hidden.
 {auto load=[&](const char* file,Snapshot& s){std::ifstream f(std::string("tests/fixtures/")+file);JsonDocument p;assert(!deserializeJson(p,f,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30)));assert(decodeScores(p,1,"20261226",1798300000,s,"",true));};
  auto game=[](int type,int week,const char* state){Game g;g.id=std::to_string(type*100+week)+state;g.start="2027-01-10T18:00Z";g.state=state;g.week=week;g.seasonType=type;g.away={"1","A","AAA","7"};g.home={"2","B","BBB","3"};return g;};
  auto ahead=[&](int league,std::vector<Game> games,const char* day){Snapshot s;s.league=league;s.games=games;return weeksAhead(s,day);};typedef std::vector<int> W;
  Snapshot tbd;load("nfl-playoffs-tbd.json",tbd);assert(tbd.games.empty());
  Snapshot wk18;load("nfl-week18-tbd.json",wk18);assert(wk18.games.size()==2&&gameDate(wk18.games[0])=="20270110"&&kickoffLabel(wk18.games[0])=="TIME TBD");
  setenv("TZ","PST8PDT,M3.2.0,M11.1.0",1);tzset();assert(gameDate(wk18.games[0])=="20270110");setenv("TZ","EST5EDT,M3.2.0,M11.1.0",1);tzset();
  Snapshot wc;load("nfl-wildcard.json",wc);assert(wc.games.size()==2&&weekLabel(1,wc.games[0])=="WILD CARD"&&weekKey(wc.games[0])==101);
  assert(ahead(1,{game(2,16,"post"),game(2,17,"pre")},"20270102")==(W{17,18}));
  assert(ahead(1,{game(2,17,"post"),game(2,18,"pre")},"20270108")==(W{18,101}));
  assert(ahead(1,{game(2,18,"post")},"20270111")==(W{18,101,102})); // the regular season is over: the wild card is next
  assert(ahead(1,{game(2,18,"post"),game(3,1,"pre")},"20270115")==(W{101,102,103}));
  assert(ahead(1,{game(3,3,"post")},"20270201")==(W{103,104,105})); // past the Pro Bowl, if there is one, to the Super Bowl
  assert(ahead(1,{game(3,4,"post")},"20270216")==(W{104,105}));assert(ahead(1,{},"20270701").empty());
  assert(ahead(3,{},"20270108")==(W{101})&&ahead(3,{game(3,1,"post")},"20270112")==(W{101})&&ahead(3,{game(2,15,"post")},"20261212")==(W{101})&&ahead(3,{game(2,16,"pre")},"20261211")==(W{16,101}));
  assert(ahead(3,{game(2,9,"post"),game(2,10,"pre")},"20261107")==(W{10,11})&&ahead(3,{},"20270801").empty());
  Game sb=game(3,4,"pre");assert(weekLabel(1,sb)=="SUPER BOWL");sb.away.id="31";sb.home.id="32";assert(weekLabel(1,sb)=="PRO BOWL");assert(weekLabel(3,game(3,1,"pre"))=="BOWL GAMES");
  Snapshot mix;mix.league=1;mix.games={game(2,18,"pre"),game(3,1,"pre")};assert(sectionedOrder(mix,{0,1},true).size()==1); // week 18 first
  mix.games={game(3,1,"pre"),game(3,2,"pre")};assert(sectionedOrder(mix,{0,1},true).size()==2);}
 // Team schedule: every date kept, nested scores read, season type from `seasonType`; the page keeps results plus one upcoming game.
 {std::ifstream f("tests/fixtures/nfl-schedule.json");JsonDocument parsed;assert(!deserializeJson(parsed,f,DeserializationOption::Filter(filter),DeserializationOption::NestingLimit(30)));
  Snapshot s;assert(decodeScores(parsed,1,"20260929",1790460000,s,"",true));assert(s.games.size()==3);
  int post=0,pre=0;for(auto& g:s.games){if(g.state=="post"){post++;assert(!g.home.score.empty()&&g.home.score!="--"&&g.seasonType==2&&g.week>0);}if(g.state=="pre")pre++;}assert(post==2&&pre==1);
  Game later=s.games[0];later.id="far";later.state="pre";later.start="2026-12-25T18:00Z";s.games.push_back(later);Game soon=later;soon.id="soon";soon.start="2026-09-30T01:00Z";s.games.push_back(soon);
  s.team="12";trimUpcoming(s);assert(s.games.size()==3);assert(s.games[0].id=="soon");int pres=0;for(auto& g:s.games)if(g.state=="pre")pres++;assert(pres==1);for(size_t i=1;i<s.games.size();i++)assert(isoEpoch(s.games[i-1].start)>=isoEpoch(s.games[i].start));
  JsonDocument c;encodeCache(s,c);Snapshot back;assert(decodeCache(c,back));assert(back.team=="12"&&back.games.size()==s.games.size());}
 // Matchup detail: records, line scores, sport-specific stat lines and headline from real scoreboard events.
 {const char* files[]={"nfl-detail","mlb-detail","nba-detail"};const char* ids[]={"401872953","401907965","401705663"};int lg[]={1,0,2};JsonDocument df;makeDetailFilter(df);
  for(int i=0;i<3;i++){std::ifstream f(std::string("tests/fixtures/")+files[i]+".json");JsonDocument parsed;assert(!deserializeJson(parsed,f,DeserializationOption::Filter(df),DeserializationOption::NestingLimit(30)));
   GameDetail d;assert(decodeDetail(parsed,ids[i],lg[i],d));assert(d.id==ids[i]&&!d.awayRecord.empty()&&!d.homeRecord.empty()&&!d.stats.empty());GameDetail none;assert(!decodeDetail(parsed,"nope",lg[i],none));
   if(i==0){assert(d.awayLine.size()==4&&d.homeLine.size()==4);assert(d.stats[0].label=="PASS"&&d.stats[0].away.empty()!=d.stats[0].home.empty()&&(d.stats[0].away+d.stats[0].home).find("226")!=std::string::npos);assert(!d.headline.empty());}
   if(i==1){assert(d.awayLine.size()>=8&&!d.awayHits.empty()&&!d.homeErrors.empty());}
   if(i==2){assert(d.stats[0].label=="FG%"&&d.awayLine.size()==4);}
  }
  assert(leaderText("J. Herbert","20/34, 226 YDS, 1 TD, 1 INT",1)=="Herbert 226");assert(leaderText("J. Cook III","24 CAR, 154 YDS, 1 TD",1)=="Cook III 154");assert(leaderText("T. Young","29",2)=="Young 29");assert(leaderText("A. Judge","1-3, HR, 3 RBI, R",0)=="Judge 1-3 HR");assert(leaderText("Bartholomew-Longname","12 REC, 140 YDS",3).size()<=13);assert(leaderText("J.K. Dobbins","12 CAR, 49 YDS",1)=="Dobbins 49");}
 // Football game summary: per-team leaders, totals, records, line scores, headline.
 {std::ifstream f("tests/fixtures/nfl-summary.json");JsonDocument sf;makeSummaryFilter(sf);JsonDocument parsed;assert(!deserializeJson(parsed,f,DeserializationOption::Filter(sf),DeserializationOption::NestingLimit(30)));
  GameDetail d;assert(decodeSummary(parsed,"401872953",1,d));assert(d.awayRecord=="0-3"&&d.homeRecord=="3-0");assert(d.awayLine.size()==4&&d.homeLine[3]==14);
  assert(d.stats.size()==5&&d.stats[0].label=="PASS"&&d.stats[0].away=="Herbert 226"&&d.stats[0].home=="Allen 204");assert(d.stats[1].home=="Cook III 154");assert(d.stats[3].label=="TOT YDS"&&d.stats[3].away=="348"&&d.stats[4].label=="TURNOVR"&&d.stats[4].home=="5");assert(d.headline.find("Bills")!=std::string::npos);}
 // Standings: divisions under conferences (pro), conferences (college), team lookup, group matching, cache round trip.
 {const char* files[]={"mlb","nfl","nba","cfb"};JsonDocument sf;makeStandingsFilter(sf);
  for(int l=0;l<4;l++){std::ifstream f(std::string("tests/fixtures/")+files[l]+"-standings.json");JsonDocument parsed;auto err=deserializeJson(parsed,f,DeserializationOption::Filter(sf),DeserializationOption::NestingLimit(30));if(err){std::cerr<<files[l]<<": "<<err.c_str()<<"\n";return 1;}
   Standings st;assert(decodeStandings(parsed,l,1790460000,st));
   if(l==1){assert(st.groups.size()==10);int d,c;teamGroups(st,"3",d,c);assert(d>=0&&c>=0&&st.groups[d].name=="NFC North"&&st.groups[c].abbr=="NFC"&&st.groups[d].rows.size()==4&&st.groups[c].rows.size()==16);
    assert(findGroup(st,"nfc north")==d&&findGroup(st,"NFC")==c&&findGroup(st,"afc east")>=0&&findGroup(st,"nowhere")==-1);const auto& r=st.groups[d].rows[0];assert(!r.record.empty()&&!r.pct.empty()&&r.record.find('-')!=std::string::npos);
    for(size_t i=1;i<st.groups[c].rows.size();i++)assert(st.groups[c].rows[i-1].seed<=st.groups[c].rows[i].seed||st.groups[c].rows[i].seed==0);}
   if(l==0){int d,c;teamGroups(st,"10",d,c);assert(d>=0&&st.groups[d].name=="American League East"&&st.groups[c].rows.size()==15&&!st.groups[d].rows[0].extra.empty());}
   if(l==2){int d,c;teamGroups(st,"2",d,c);assert(d>=0&&st.groups[d].name=="Atlantic"&&st.groups[c].abbr=="East");}
   if(l==3){std::ifstream sf2("tests/fixtures/cfb-sec-standings.json");JsonDocument one;assert(!deserializeJson(one,sf2,DeserializationOption::Filter(sf),DeserializationOption::NestingLimit(30)));Standings sec;assert(decodeStandings(one,3,1790460000,sec,"8"));assert(sec.groups.size()==1&&sec.scope=="8"&&sec.groups[0].abbr=="sec"&&sec.groups[0].rows.size()==16);
    assert(cfbConferenceId("SEC")=="8"&&cfbConferenceId("Big Ten")=="5"&&cfbConferenceId("the ACC standings")=="1"&&cfbConferenceId("nowhere").empty());
    int d,c;teamGroups(st,"333",d,c);assert(d==-1&&c>=0&&st.groups[c].abbr=="sec"&&st.groups[c].rows[0].record.find('-')!=std::string::npos&&st.groups[c].rows[0].extra.find('-')!=std::string::npos);assert(findGroup(st,"SEC")==c);
    int d2,c2;teamGroups(st,st.groups[findGroup(st,"Sun Belt - East")].rows[0].id,d2,c2);assert(d2>=0&&c2>=0&&st.groups[c2].abbr=="belt");}
   JsonDocument cache;encodeStandings(st,cache);Standings back;assert(decodeStandingsCache(cache,back));assert(back.groups.size()==st.groups.size()&&back.groups[0].rows.size()==st.groups[0].rows.size()&&back.groups[0].rows[0].record==st.groups[0].rows[0].record);}}
 // Home feed: played/in-progress games from every league, newest first, capped.
 {Snapshot a;a.league=0;Game g1;g1.id="a1";g1.start="2026-09-29T22:00Z";g1.state="in";Game g2;g2.id="a2";g2.start="2026-09-30T23:00Z";g2.state="pre";a.games={g2,g1};
  Snapshot b;b.league=1;Game g3;g3.id="b1";g3.start="2026-09-28T00:15Z";g3.state="post";Game g4;g4.id="b2";g4.start="2026-09-29T23:15Z";g4.state="post";b.games={g4,g3};
  const Snapshot* f[5]={&a,&b,nullptr,nullptr,nullptr};auto rec=recentGames(f,10);assert(rec.size()==3&&rec[0].game.id=="b2"&&rec[1].game.id=="a1"&&rec[2].game.id=="b1"&&rec[0].league==1);assert(recentGames(f,2).size()==2);
  // Nobody followed: per league, the next game above the last result (a live game in the result's place).
  auto grp=recentGamesGrouped(f,1000);assert(grp.size()==3&&grp[0].league==0&&grp[0].next&&grp[0].game.id=="a2"&&grp[1].game.id=="a1"&&grp[2].league==1&&grp[2].game.id=="b2"&&grp[0].header.empty()); // MLB's next game is the newest, so MLB leads: next, then the live game; NFL has only a result
  auto tight=recentGamesGrouped(f,28+56+56);assert(tight.size()==2&&tight[0].game.id=="a2"&&tight[1].game.id=="a1"); // MLB's pair fills it; the NFL group needs a divider and a row, which no longer fit
  // Followed teams: two rows each, grouped by league; a shared game is one row; a team with nothing saved adds nothing.
  g1.away={"10","New York Yankees","NYY","4"};g1.home={"2","Boston Red Sox","BOS","2"};g2.away={"2","Boston Red Sox","BOS","0"};g2.home={"10","New York Yankees","NYY","0"};a.games={g2,g1};
  std::vector<Favorite> none,sox{{0,"2","Boston Red Sox"}},both{{0,"2","Boston Red Sox"},{0,"10","New York Yankees"}},bears{{1,"3","Chicago Bears"}},mixed{{1,"3","Chicago Bears"},{0,"10","New York Yankees"}};
  assert(recentGamesGrouped(f,1000,56,28,&none).size()==3);
  auto mine=recentGamesGrouped(f,1000,56,28,&sox);assert(mine.size()==2&&mine[0].next&&mine[0].game.id=="a2"&&mine[1].game.id=="a1"&&mine[0].league==0&&mine[0].header=="Boston Red Sox"); // NFL games are not theirs; rows carry the team for the divider
  assert(recentGamesGrouped(f,1000,56,28,&both).size()==4); // the two followed teams meet: each gets its own pair under its own name
  assert(recentGamesGrouped(f,1000,56,28,&bears).empty());
  auto mix=recentGamesGrouped(f,1000,56,28,&mixed);assert(mix.size()==2&&mix[0].league==0);
  // Order: whoever plays soonest first. A team whose next game is nearer leads one playing later; a team with nothing ahead goes last.
  Game g5;g5.id="b3";g5.start="2026-10-02T00:00Z";g5.state="pre";g5.away={"3","Chicago Bears","CHI","0"};g5.home={"12","Kansas City Chiefs","KC","0"};b.games={g5,g4,g3};
  Game g6;g6.id="a3";g6.start="2026-10-05T00:00Z";g6.state="pre";g6.away={"10","New York Yankees","NYY","0"};g6.home={"7","Tampa Bay Rays","TB","0"};g1.state="post";a.games={g6,g1};
  std::vector<Favorite> three{{0,"10","New York Yankees"},{1,"3","Chicago Bears"},{0,"2","Boston Red Sox"}};
  auto soon=recentGamesGrouped(f,1000,56,28,&three);assert(soon.size()==4&&soon[0].header=="Chicago Bears"&&soon[1].header=="New York Yankees"&&soon[3].header=="Boston Red Sox"); // Bears 10/2 (next only), Yankees 10/5 (next and last), Red Sox nothing ahead
  a.games={g2,g1};b.games={g4,g3};}
 // Voice: JSON escaping, grounded context, reply parsing with team resolution, wrapping.
 {assert(jsonEscape("a\"b\\c\nd")=="a\\\"b\\\\c\\nd");
  Snapshot nfl;nfl.league=1;Game g;g.id="x";g.start="2026-09-27T20:25Z";g.state="post";g.status="Final";g.week=3;g.seasonType=2;g.away={"14","Los Angeles Rams","LAR","26"};g.home={"7","Denver Broncos","DEN","30"};nfl.games.push_back(g);
  const Snapshot* feeds[5]={nullptr,&nfl,nullptr,nullptr,nullptr};std::vector<Favorite> favs{{1,"3","Chicago Bears"}};
  std::string ctx=voiceContext(feeds,favs,isoEpoch("2026-09-30T14:00Z"));
  assert(ctx.find("NFL: LAR (away) 26 at DEN (home) 30 (FINAL, SUN 9/27, week 3, DEN won)")!=std::string::npos);assert(ctx.find("MLB: nothing saved")!=std::string::npos);assert(ctx.find("Chicago Bears (NFL)")!=std::string::npos);
  const char* reply="{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\": \\\"Rams score\\\", \\\"action\\\": \\\"open_game\\\", \\\"league\\\": \\\"NFL\\\", \\\"team\\\": \\\"lar\\\", \\\"opponent\\\": null, \\\"answer\\\": \\\"Opening the Rams game\\\"}\"}}]}";
  JsonDocument d;assert(!deserializeJson(d,reply));VoiceReply r=parseVoiceReply(d,feeds);
  assert(r.ok&&r.heard=="Rams score"&&r.action==VoiceAction::OpenGame&&r.league==1&&r.teamId=="14"&&r.teamName=="Los Angeles Rams"&&r.gameId=="x");
  JsonDocument d2;deserializeJson(d2,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"Bears next game\\\",\\\"action\\\":\\\"open_team\\\",\\\"league\\\":\\\"NFL\\\",\\\"team\\\":\\\"CHI\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
  VoiceReply t2=parseVoiceReply(d2,feeds);assert(t2.ok&&t2.action==VoiceAction::OpenLeague&&t2.league==1); // CHI is not in the saved games, so the league page
  JsonDocument d3;deserializeJson(d3,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"Rams vs Broncos\\\",\\\"action\\\":\\\"open_game\\\",\\\"league\\\":null,\\\"team\\\":\\\"LAR\\\",\\\"opponent\\\":\\\"KC\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
  VoiceReply t3=parseVoiceReply(d3,feeds);assert(t3.ok&&t3.action==VoiceAction::OpenTeam&&t3.teamId=="14"); // no LAR-KC game saved: the team page instead
  JsonDocument d4;deserializeJson(d4,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"who is taller\\\",\\\"action\\\":\\\"answer\\\",\\\"league\\\":null,\\\"team\\\":null,\\\"answer\\\":\\\"I don't have that.\\\"}\"}}]}");
  VoiceReply t4=parseVoiceReply(d4,feeds);assert(t4.ok&&t4.action==VoiceAction::Answer&&t4.answer=="I don't have that.");
  JsonDocument d5;deserializeJson(d5,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"1985 Super Bowl\\\",\\\"action\\\":\\\"fact\\\",\\\"league\\\":\\\"NFL\\\",\\\"team\\\":null,\\\"answer\\\":\\\"The 49ers won Super Bowl XIX in January 1985.\\\"}\"}}]}");
  VoiceReply t5=parseVoiceReply(d5,feeds);assert(t5.ok&&t5.action==VoiceAction::Fact&&t5.league==1&&t5.answer.find("49ers")!=std::string::npos);
  JsonDocument f6;deserializeJson(f6,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"follow the Rams\\\",\\\"action\\\":\\\"follow_team\\\",\\\"league\\\":\\\"NFL\\\",\\\"team\\\":\\\"LAR\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
  VoiceReply f6r=parseVoiceReply(f6,feeds);assert(f6r.ok&&f6r.action==VoiceAction::Follow&&f6r.league==1&&f6r.teamId=="14"&&f6r.answer=="Added the Los Angeles Rams to your favorites tab on the home screen."); // resolved through the saved game
  JsonDocument f7;deserializeJson(f7,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"stop following the Bears\\\",\\\"action\\\":\\\"unfollow_team\\\",\\\"league\\\":\\\"NFL\\\",\\\"team\\\":\\\"CHI\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
  VoiceReply f7r=parseVoiceReply(f7,feeds);assert(f7r.ok&&f7r.action==VoiceAction::Unfollow&&f7r.league==1&&f7r.teamId=="3"&&f7r.teamName=="Chicago Bears"); // no saved Bears game: the bundled directory knows them
  Snapshot nba;nba.league=2;Game bulls=g;bulls.id="y";bulls.away={"4","Chicago Bulls","CHI","99"};bulls.home={"5","Boston Celtics","BOS","101"};nba.games.push_back(bulls);const Snapshot* two[5]={nullptr,&nfl,&nba,nullptr,nullptr};
  VoiceReply f8r=parseVoiceReply(f7,two);assert(f8r.ok&&f8r.action==VoiceAction::Unfollow&&f8r.league==1&&f8r.teamId=="3"); // the Bulls share CHI but were not asked for
  auto cavs=[&](const char* content){JsonDocument x;deserializeJson(x,std::string("{\"choices\":[{\"message\":{\"content\":\"")+jsonEscape(content)+"\"}}]}");return parseVoiceReply(x,two);};
  VoiceReply c1=cavs("{\"heard\":\"favorite the Cavs\",\"action\":\"follow_team\",\"league\":\"NBA\",\"team\":\"CLE\",\"team_name\":\"Cleveland Cavaliers\"}");assert(c1.ok&&c1.action==VoiceAction::Follow&&c1.league==2&&c1.teamId=="5"&&c1.teamName=="Cleveland Cavaliers"); // no Cavs game saved
  VoiceReply c2=cavs("{\"heard\":\"follow the Cavs\",\"action\":\"follow_team\",\"league\":null,\"team\":\"CLE\",\"team_name\":\"Cavaliers\"}");assert(c2.ok&&c2.action==VoiceAction::Follow&&c2.league==2&&c2.teamId=="5"); // the name settles the league
  VoiceReply c5=cavs("{\"heard\":\"follow the Cavaliers\",\"action\":\"follow_team\",\"league\":null,\"team\":\"CAV\",\"team_name\":null}");assert(c5.ok&&c5.action==VoiceAction::Follow&&c5.league==2&&c5.teamId=="5"); // a made-up abbreviation: the heard words name the team
  VoiceReply c6=cavs("{\"heard\":\"add the Cleveland Cavaliers\",\"action\":\"follow_team\",\"league\":null,\"team\":\"CLE\",\"team_name\":null}");assert(c6.ok&&c6.league==2&&c6.teamId=="5"); // CLE is three teams; the heard name is one
  VoiceReply c3=cavs("{\"heard\":\"follow Cleveland\",\"action\":\"follow_team\",\"league\":null,\"team\":\"CLE\",\"team_name\":null}");assert(c3.ok&&c3.action==VoiceAction::Answer&&c3.answer=="Which one: the Cleveland Guardians, Cleveland Browns or Cleveland Cavaliers?"); // CLE alone is three teams
  {Snapshot mlb;mlb.league=0;Game gu=g;gu.away={"5","Cleveland Guardians","CLE","3"};gu.home={"2","Boston Red Sox","BOS","4"};mlb.games.push_back(gu);const Snapshot* withMlb[5]={&mlb,&nfl,&nba,nullptr,nullptr};
   JsonDocument x;deserializeJson(x,std::string("{\"choices\":[{\"message\":{\"content\":\"")+jsonEscape("{\"heard\":\"follow the Cavs\",\"action\":\"follow_team\",\"league\":null,\"team\":\"CLE\",\"team_name\":\"Cleveland Cavaliers\"}")+"\"}}]}");
   VoiceReply c4=parseVoiceReply(x,withMlb);assert(c4.ok&&c4.action==VoiceAction::Follow&&c4.league==2&&c4.teamId=="5");} // a saved Guardians game does not capture the Cavs
  JsonDocument f9;deserializeJson(f9,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"follow the Bulls\\\",\\\"action\\\":\\\"follow_team\\\",\\\"league\\\":\\\"NBA\\\",\\\"team\\\":\\\"CHI\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
  VoiceReply f9r=parseVoiceReply(f9,two);assert(f9r.ok&&f9r.action==VoiceAction::Follow&&f9r.league==2&&f9r.teamId=="4");
  JsonDocument d6;deserializeJson(d6,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"x\\\",\\\"action\\\":\\\"fact\\\",\\\"answer\\\":\\\"\\\"}\"}}]}");assert(!parseVoiceReply(d6,feeds).ok);
  JsonDocument d7;deserializeJson(d7,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"last Super Bowl\\\",\\\"action\\\":\\\"fact\\\",\\\"answer\\\":\\\"I'm not sure about that one.\\\",\\\"needs_lookup\\\":true}\"}}]}");
  VoiceReply t7=parseVoiceReply(d7,feeds);assert(t7.ok&&t7.action==VoiceAction::Fact&&t7.lookup);
  JsonDocument l1;deserializeJson(l1,"{\"choices\":[{\"message\":{\"content\":\"```json\\n{\\n \\\"answer\\\": \\\"The Seattle Seahawks won Super Bowl LX in 2026, defeating the Patriots 29-13. [nbc.com](https://www.nbc.com/x), [espn.com](https://espn.com/y)\\\"}\\n```\"}}]}");
  assert(parseLookupReply(l1)=="The Seattle Seahawks won Super Bowl LX in 2026, defeating the Patriots 29-13.");
  JsonDocument l2;deserializeJson(l2,"{\"choices\":[{\"message\":{\"content\":\"The Dodgers won the 2025 World Series.\"}}]}");assert(parseLookupReply(l2)=="The Dodgers won the 2025 World Series.");
  assert(lookupRequestBody("who won?","Sep 30").find("\"plugins\":[{\"id\":\"web\"")!=std::string::npos);
  JsonDocument e;deserializeJson(e,"{\"error\":{\"message\":\"Invalid key\"}}");VoiceReply bad=parseVoiceReply(e,feeds);assert(!bad.ok&&bad.error=="Invalid key");
  JsonDocument n;deserializeJson(n,"{\"choices\":[{\"message\":{\"content\":\"not json\"}}]}");assert(!parseVoiceReply(n,feeds).ok);
  auto lines=wrapLines("The Rams lost to the Broncos thirty to twenty six on Sunday night",20,3);assert(lines.size()==3&&lines[0]=="The Rams lost to the"&&lines[2].size()<=20);
  assert(wrapLines("short",36,4).size()==1);assert(leagueIndex("cfb")==3&&leagueIndex("")==-1);
  // Models retire: every request names more than one, and the backup leaves the first out.
  {JsonDocument m;assert(!deserializeJson(m,lookupRequestBody("who \"won\"?","Sep 30")));assert(m["models"].size()==3&&m["models"][0]==m["model"]);
   JsonDocument b;assert(!deserializeJson(b,lookupRequestBody("who won?","Sep 30",true)));assert(b["models"].size()==2&&b["model"]==m["models"][1]);
   assert(voiceTryBackup(400)&&voiceTryBackup(404)&&voiceTryBackup(503)&&!voiceTryBackup(200)&&!voiceTryBackup(401)&&!voiceTryBackup(402)&&!voiceTryBackup(-1));}
  // Spoken replies: both speech models know every voice, and samples split across network reads come out whole.
  for(int k=0;k<TTS_MODEL_COUNT;k++)for(const char* v:TTS_VOICES){JsonDocument t;assert(!deserializeJson(t,ttsRequestBody("Go \"Bears\"",v,k)));assert(t["input"]=="Go \"Bears\""&&t["response_format"]=="pcm"&&strlen(t["voice"].as<const char*>())>2);}
  {PcmAligner al;std::vector<uint8_t> got;uint8_t next=0,buf[10];for(int n:{3,1,1,4,2,5,8}){for(int i=0;i<n;i++)buf[1+i]=next++;al.push(buf+1,n,[&](const uint8_t* p,size_t len){assert(len%2==0);got.insert(got.end(),p,p+len);});}
   assert(got.size()==24);for(size_t i=0;i<got.size();i++)assert(got[i]==i);}
  std::vector<int16_t> clip(16000*3,0);for(size_t i=16000;i<32000;i++)clip[i]=(int16_t)((i%40<20)?3000:-3000);
  auto cut=trimSilence(clip.data(),clip.size(),16000);assert(cut.first>=16000-8*320&&cut.first<=16000&&cut.first+cut.second>=32000&&cut.first+cut.second<=32000+12*320);
  std::vector<int16_t> quiet(16000,5);auto keep=trimSilence(quiet.data(),quiet.size(),16000);assert(keep.first==0&&keep.second==quiet.size());}
  // Upcoming games: sections, NEXT rows, the merge ahead, the current week, Top-25 filtering, cache rank.
  {Snapshot s;s.league=1;s.date="20260930";s.updated=1790800000;s.span=14;
   Game a;a.id="live";a.state="in";a.start="2026-09-30T23:00Z";a.week=4;a.seasonType=2;Game b;b.id="next2";b.state="pre";b.start="2026-10-04T17:00Z";b.week=4;b.seasonType=2;
   Game c;c.id="next1";c.state="pre";c.start="2026-10-01T23:15Z";c.week=4;c.seasonType=2;Game d;d.id="old";d.state="post";d.start="2026-09-27T17:00Z";d.week=3;d.seasonType=2;Game e;e.id="older";e.state="post";e.start="2026-09-20T17:00Z";e.week=2;e.seasonType=2;
   for(Game* g:{&a,&b,&c,&d,&e}){g->away={"1","A","AAA","0"};g->home={"2","B","BBB","0"};}
   s.games={b,a,d,c,e};std::vector<int> ids{0,1,2,3,4};const auto order=sectionedOrder(s,ids);
   assert(order.size()==5&&order[0].section==Section::Live&&s.games[ids[order[0].pos]].id=="live"&&s.games[ids[order[1].pos]].id=="next1"&&s.games[ids[order[2].pos]].id=="next2"&&s.games[ids[order[3].pos]].id=="old"&&s.games[ids[order[4].pos]].id=="older");
   {Game f=b;f.id="nextweek";f.start="2026-10-08T00:15Z";f.week=5;Snapshot w=s;w.games.push_back(f);std::vector<int> all{0,1,2,3,4,5};
    assert(sectionedOrder(w,all).size()==6&&sectionedOrder(w,all,true).size()==5); // the league scoreboard holds week 5 back while week 4 is in play; a team page shows it
    for(auto& g:w.games)if(g.week==4)g.state="post";assert(sectionedOrder(w,all,true).size()==6&&w.games[all[sectionedOrder(w,all,true)[0].pos]].id=="nextweek");} // week 4 done: week 5 is next
   assert(currentWeek(s)==4);Snapshot done=s;done.games={d,e};assert(currentWeek(done)==4);assert(sectionName(Section::Next)==std::string("UP NEXT"));
   const Snapshot* f[5]={nullptr,&s,nullptr,nullptr,nullptr};auto rows=recentGamesGrouped(f,28+56*4);assert(rows.size()==2&&rows[0].next&&rows[0].game.id=="next1"&&rows[1].game.id=="live"&&!rows[1].next); // the soonest upcoming, then the live game
   Snapshot part;Game n;n.id="wk5";n.state="pre";n.start="2026-10-11T17:00Z";n.week=5;n.seasonType=2;n.away=a.away;n.home=a.home;Game far;far=n;far.id="far";far.start="2026-10-25T17:00Z";part.games={n,far,b};
   mergeUpcoming(s,part,"20260930",14,1790800000);int pre=0;bool hasFar=false,hasWk5=false;for(const auto& g:s.games){if(g.state=="pre")pre++;if(g.id=="far")hasFar=true;if(g.id=="wk5")hasWk5=true;}
   assert(hasWk5&&!hasFar&&pre==2&&s.upcomingAt==1790800000); // next1 (today-dated, kept) + wk5; next2 was replaced by the fresh set which carried it... 
   JsonDocument cache;encodeCache(s,cache);Snapshot back;assert(decodeCache(cache,back)&&back.upcomingAt==1790800000);
   JsonDocument rj;deserializeJson(rj,"{\"events\":[{\"id\":\"1\",\"date\":\"2026-10-03T19:30Z\",\"status\":{\"type\":{\"state\":\"pre\",\"shortDetail\":\"3:30 PM\"}},\"competitions\":[{\"competitors\":[{\"homeAway\":\"home\",\"score\":\"0\",\"curatedRank\":{\"current\":5},\"team\":{\"id\":\"1\",\"displayName\":\"Ohio State\",\"abbreviation\":\"OSU\"}},{\"homeAway\":\"away\",\"score\":\"0\",\"curatedRank\":{\"current\":99},\"team\":{\"id\":\"2\",\"displayName\":\"Rutgers\",\"abbreviation\":\"RUTG\"}}]}]},{\"id\":\"2\",\"date\":\"2026-10-03T20:00Z\",\"status\":{\"type\":{\"state\":\"pre\",\"shortDetail\":\"4:00 PM\"}},\"competitions\":[{\"competitors\":[{\"homeAway\":\"home\",\"score\":\"0\",\"curatedRank\":{\"current\":99},\"team\":{\"id\":\"3\",\"displayName\":\"Akron\",\"abbreviation\":\"AKR\"}},{\"homeAway\":\"away\",\"score\":\"0\",\"curatedRank\":{\"current\":99},\"team\":{\"id\":\"4\",\"displayName\":\"Kent State\",\"abbreviation\":\"KENT\"}}]}]}]}");
   Snapshot ranked;assert(decodeScores(rj,3,"20261003",1790800000,ranked,"",true,true)&&ranked.games.size()==1&&ranked.games[0].home.rank==5&&ranked.games[0].away.rank==0);
   Snapshot allg;assert(decodeScores(rj,3,"20261003",1790800000,allg,"",true,false)&&allg.games.size()==2);
   JsonDocument c2;encodeCache(ranked,c2);Snapshot b2;assert(decodeCache(c2,b2)&&b2.games[0].home.rank==5);}
  // Game-aware refresh: live or imminent games keep the 15-minute cadence; otherwise sleep until the next start, at most six hours.
  {const int64_t now=1790800000;Snapshot live;live.updated=now-60;Game a;a.state="in";a.start="2026-09-30T23:00Z";live.games={a};
   Snapshot soon;soon.updated=now-60;Game b;b.state="pre";b.start="2026-09-30T21:30:00Z";soon.games={b}; // 1790800000 is 2026-09-30T20:26:40Z
   Snapshot later;later.updated=now-60;Game c;c.state="pre";c.start="2026-10-01T17:00Z";later.games={c};
   Snapshot done;done.updated=now-60;Game d;d.state="post";d.start="2026-09-29T23:00Z";done.games={d};
   Snapshot old=done;old.updated=now-13*3600;
   assert(leagueActive(live,now)&&!leagueActive(soon,now)&&!leagueActive(later,now)&&!leagueActive(done,now));
   Game e;e.state="pre";e.start="2026-09-30T20:35Z";Snapshot imminent;imminent.updated=now;imminent.games={e};assert(leagueActive(imminent,now));
   Game f;f.state="pre";f.start="2026-09-30T18:00Z";Snapshot overdue=imminent;overdue.games={f};assert(leagueActive(overdue,now)); // should have started: the cache is behind
   assert(nextGameStart(soon,now)==isoEpoch("2026-09-30T21:30:00Z")&&nextGameStart(done,now)==0);
   const Snapshot* a1[5]={&live,&done,nullptr,&later,nullptr};assert(refreshDelay(a1,now)==900&&refreshMask(a1,now)==(1|4));
   const Snapshot* a2[5]={&soon,&done,&later,nullptr,nullptr};assert(refreshDelay(a2,now)==isoEpoch("2026-09-30T21:30:00Z")-now&&refreshMask(a2,now)==8);
   const Snapshot* a3[5]={&done,&done,&done,&done,nullptr};assert(refreshDelay(a3,now)==6*3600&&refreshMask(a3,now)==0);
   const Snapshot* a4[5]={&old,&done,&done,&done,nullptr};assert(refreshMask(a4,now)==1);
   const Snapshot* a5[5]={&later,&done,&done,&done,nullptr};assert(refreshDelay(a5,now)==6*3600);}
  // Weather: Open-Meteo and ipinfo decoding, words, icons, cache roundtrip.
  {JsonDocument wj;deserializeJson(wj,"{\"current\":{\"time\":\"2026-09-30T20:45\",\"temperature_2m\":61.8,\"weather_code\":3,\"is_day\":0},\"daily\":{\"temperature_2m_max\":[64.7],\"temperature_2m_min\":[58.9],\"precipitation_probability_max\":[92]}}");
   Weather w;w.city="Williamsburg";assert(decodeWeather(wj,1790800000,w)&&w.valid&&w.temp==62&&w.high==65&&w.low==59&&w.rain==92&&w.code==3&&!w.day&&w.city=="Williamsburg");
   assert(weatherLine(w)=="HI 65  LO 59  RAIN 92%  CLOUDY");assert(weatherSpeech(w).rfind("now 62 F and cloudy in Williamsburg; today high 65, low 59, 92% chance of rain",0)==0);
   {std::ifstream wf("tests/fixtures/weather.json");JsonDocument full;assert(!deserializeJson(full,wf));Weather f;f.city="Painesville";assert(decodeWeather(full,1790800000,f)&&f.days.size()==7&&f.days[0].date=="2026-09-30"&&f.days[2].code==63&&f.days[2].high==73&&f.days[2].low==54&&f.days[2].rain==89);
    assert(weatherDayName(f.days[0].date,0)=="TODAY"&&weatherDayName(f.days[1].date,1)=="THU 10/1"&&weatherDayName("2026-10-04",4)=="SUN 10/4");
    Weather rt;assert(decodeWeatherCache(encodeWeatherCache(f),rt)&&rt.days.size()==7&&rt.days[6].date=="2026-10-06"&&rt.days[6].high==54&&rt.days[6].rain==1&&rt.city=="Painesville");
    assert(weatherSpeech(f).find("FRI 10/2 high 73 low 54 89% rain rain")!=std::string::npos);}
   assert(std::string(weatherWord(0))=="CLEAR"&&std::string(weatherWord(61))=="RAIN"&&std::string(weatherWord(95))=="THUNDERSTORMS"&&weatherIcon(0,false)==1&&weatherIcon(2,true)==2&&weatherIcon(80,true)==4);
   Weather back;assert(decodeWeatherCache(encodeWeatherCache(w),back)&&back.temp==62&&back.city=="Williamsburg"&&back.fetched==1790800000&&!back.day);assert(!decodeWeatherCache("",back));
   JsonDocument lj;deserializeJson(lj,"{\"city\":\"Williamsburg\",\"loc\":\"39.0542,-84.0530\"}");std::string la,lo,ci;assert(decodeLocation(lj,la,lo,ci)&&la=="39.0542"&&lo=="-84.0530"&&ci=="Williamsburg");
   assert(weatherUrl(la,lo).find("latitude=39.0542&longitude=-84.0530")!=std::string::npos);
   JsonDocument gj;deserializeJson(gj,"{\"results\":[{\"name\":\"Painesville\",\"latitude\":41.72449,\"longitude\":-81.24566,\"postcodes\":[\"44077\"]}]}");assert(decodeGeocode(gj,la,lo,ci)&&la=="41.7245"&&lo=="-81.2457"&&ci=="Painesville");
   JsonDocument ej;deserializeJson(ej,"{\"generationtime_ms\":0.1}");assert(!decodeGeocode(ej,la,lo,ci));assert(geocodeUrl("New York")=="https://geocoding-api.open-meteo.com/v1/search?name=New%20York&count=1&language=en&format=json");
   const Snapshot* nf[5]={nullptr,nullptr,nullptr,nullptr,nullptr};assert(voiceContext(nf,{},1790800000,weatherSpeech(w)).find("Weather (7-day forecast): now 62 F")!=std::string::npos);}
  // Devotional: the model reply, the NVS roundtrip, the spoken text.
  {std::ifstream df("tests/fixtures/devotional.json");std::string fixture((std::istreambuf_iterator<char>(df)),std::istreambuf_iterator<char>());assert(!fixture.empty());
   JsonDocument wrap;wrap["choices"][0]["message"]["content"]=fixture;Devotional d;BibleRef ref{19,119,9};
   assert(parseDevotional(wrap,ref,"How can a young man keep his way pure? By guarding it according to Your word.",272,d)&&d.valid&&d.points.size()==3&&d.day==272);
   Devotional back;assert(decodeDevotional(encodeDevotional(d),back)&&back.valid&&back.ref.verse==9&&back.points[2]==d.points[2]&&back.prayer==d.prayer);
   const std::string speech=devotionalSpeech(d);assert(speech.find("Keep Your Way Pure")!=std::string::npos&&speech.find("Psalm 119:9 says")!=std::string::npos&&speech.find("Let's pray.")!=std::string::npos);
   assert(devotionalRequestBody(ref,d.verse,"context").find("Verse of the day: Psalm 119:9")!=std::string::npos);assert(!decodeDevotional("",back));
   const Snapshot* nf[5]={nullptr,nullptr,nullptr,nullptr,nullptr};JsonDocument vj;deserializeJson(vj,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"read today's devotional\\\",\\\"action\\\":\\\"open_devotional\\\",\\\"read\\\":true,\\\"answer\\\":\\\"ok\\\"}\"}}]}");
   VoiceReply vr=parseVoiceReply(vj,nf);assert(vr.ok&&vr.action==VoiceAction::OpenDevotional&&vr.read);
   std::ifstream ff("devotionals/out/10-01.json");std::string file((std::istreambuf_iterator<char>(ff)),std::istreambuf_iterator<char>());assert(!file.empty());
   Devotional fd;auto verseFor=[](const BibleRef& r){return r.book==19&&r.chapter==119&&r.verse==9?std::string("How can a young man keep his way pure? By guarding it according to Your word."):std::string();};
   assert(decodeDevotionalFile(file,273,{43,3,16},"fallback",verseFor,fd)&&fd.valid&&fd.fromFile&&fd.ref.book==19&&fd.ref.verse==9&&fd.title=="Clean Heart, Clean Path"&&fd.points.size()==3);
   Devotional fb;assert(decodeDevotional(encodeDevotional(fd),fb)&&fb.fromFile);assert(!decodeDevotionalFile("{}",273,{43,3,16},"x",verseFor,fb));
   assert(devotionalFileUrl(10,1)=="https://raw.githubusercontent.com/WhatsNewSaes/pockle/main/devotionals/out/10-01.json");}
  // Bible: book lookup, references, layout, verse of the day.
  assert(bibleBookIndex("John")==43&&bibleBookIndex("1 John")==62&&bibleBookIndex("First John")==62&&bibleBookIndex("Psalms")==19&&bibleBookIndex("Song of Songs")==22&&bibleBookIndex("Judg")==7&&bibleBookIndex("Jude")==65&&bibleBookIndex("Rev")==66&&bibleBookIndex("xyz")==0&&bibleBookIndex("Phil")==50);
  {BibleRef r=parseBibleRef("John 3:16");assert(r.book==43&&r.chapter==3&&r.verse==16);r=parseBibleRef("1 Corinthians 13");assert(r.book==46&&r.chapter==13&&r.verse==0);
   r=parseBibleRef("psalm 23 verse 4");assert(r.book==19&&r.chapter==23&&r.verse==4);r=parseBibleRef("Jude 24");assert(r.book==65&&r.chapter==1&&r.verse==24);
   r=parseBibleRef("john 99");assert(r.book==43&&r.chapter==1);assert(parseBibleRef("nothing here").book==0);assert(bibleBookPath("bsb",43)=="/bible/bsb/43.z");{std::string book=std::string("one\ntwo\n")+"\x1e"+"three\n"+"\x1e"+"four\n";assert(bibleChapterOf(book,1)=="one\ntwo\n"&&bibleChapterOf(book,2)=="three\n"&&bibleChapterOf(book,3)=="four\n"&&bibleChapterOf(book,4).empty());}}
  {std::ifstream jf("tests/fixtures/john3.txt");std::string text((std::istreambuf_iterator<char>(jf)),std::istreambuf_iterator<char>());auto verses=bibleVerses(text);assert(verses.size()==36);
   auto width=[](const std::string& s){return int(s.size())*6;};auto pages=paginateBible(verses,width,456,36);assert(pages.size()>=2);
   for(auto& p:pages){assert(p.lines.size()<=36);for(auto& l:p.lines){int w=0;bool firstSeg=true;for(auto& s:l.segs){w+=(firstSeg?0:6)+(s.verse?bibleMarkerWidth(s.verse):0)+width(s.text);firstSeg=false;assert(s.of>=1);}assert(w<=456);}}
   assert(pages[0].lines[0].segs[0].verse==1&&pages[0].firstVerse==1);const int p16=biblePageOf(pages,16);assert(p16>=0&&p16<(int)pages.size());
   std::string all;for(auto& p:pages)for(auto& l:p.lines)for(auto& s:l.segs)all+=s.text+" ";assert(all.find("For God so loved")!=std::string::npos);
   assert(bibleSpeakText(verses,{43,3,16}).rfind("For God so loved",0)==0);assert(bibleSpeakText(verses,{43,3,0}).size()<=620);
   auto wrapped=wrapWidth(verses[15],width,456,10);assert(wrapped.size()>=2&&wrapped[0].size()*6<=456);assert(wrapWidth("a b c",width,456,1).size()==1);}
  assert(verseOfDay(0).book==43&&verseOfDay(1).book==19&&verseOfDay(365).valid()&&verseOfDay(1000).valid());assert(bibleRefLabel({43,3,16})=="JOHN 3:16"&&bibleRefLabel({62,1,0},false)=="1 John 1");
  {const Snapshot* nf[5]={nullptr,nullptr,nullptr,nullptr,nullptr};JsonDocument bj;deserializeJson(bj,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"read John 3:16\\\",\\\"action\\\":\\\"open_bible\\\",\\\"book\\\":\\\"John\\\",\\\"chapter\\\":\\\"3\\\",\\\"verse\\\":16,\\\"read\\\":true,\\\"daily\\\":false,\\\"answer\\\":\\\"Opening John 3:16\\\"}\"}}]}");
   VoiceReply v=parseVoiceReply(bj,nf);assert(v.ok&&v.action==VoiceAction::OpenBible&&v.bible.book==43&&v.bible.chapter==3&&v.bible.verse==16&&v.read&&!v.daily);
   JsonDocument dj;deserializeJson(dj,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"verse of the day\\\",\\\"action\\\":\\\"open_bible\\\",\\\"book\\\":null,\\\"daily\\\":true,\\\"answer\\\":\\\"ok\\\"}\"}}]}");
   VoiceReply d=parseVoiceReply(dj,nf);assert(d.ok&&d.action==VoiceAction::OpenBible&&d.daily&&d.bible.book==0);
   JsonDocument hj;deserializeJson(hj,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"go to Psalm 23\\\",\\\"action\\\":\\\"open_bible\\\",\\\"answer\\\":\\\"ok\\\"}\"}}]}");
   VoiceReply h=parseVoiceReply(hj,nf);assert(h.ok&&h.bible.book==19&&h.bible.chapter==23);
   JsonDocument wj2;deserializeJson(wj2,"{\"choices\":[{\"message\":{\"content\":\"{\\\"heard\\\":\\\"will it rain tomorrow\\\",\\\"action\\\":\\\"open_weather\\\",\\\"answer\\\":\\\"Tomorrow looks dry, high 81 with a 30% chance of rain.\\\"}\"}}]}");
   VoiceReply wv=parseVoiceReply(wj2,nf);assert(wv.ok&&wv.action==VoiceAction::OpenWeather&&wv.answer.rfind("Tomorrow",0)==0);}
 // College basketball: the seasonal tab, in-season refreshes, Top-25 plus followed teams, matchup stats, conferences, voice.
 {const int64_t winter=isoEpoch("2026-11-12T17:00Z"),summer=isoEpoch("2026-07-01T17:00Z");
  assert(seasonalLeague(winter)==4&&seasonalLeague(summer)==0&&seasonalLeague(isoEpoch("2027-04-08T20:00Z"))==4&&seasonalLeague(isoEpoch("2027-04-09T20:00Z"))==0&&seasonalLeague(isoEpoch("2026-10-31T20:00Z"))==0);
  assert(tabLeague(1,winter)==1&&tabLeague(2,winter)==4&&tabLeague(2,summer)==0&&tabLeague(3,summer)==2&&tabLeague(4,winter)==3);
  assert(leagueTab(0)==2&&leagueTab(4)==2&&leagueTab(1)==1&&leagueTab(3)==4);
  assert(inSeason(4,winter)&&!inSeason(0,winter)&&inSeason(0,summer)&&!inSeason(4,summer)&&inSeason(1,summer)&&inSeason(3,winter));
  const Snapshot* none[5]={nullptr,nullptr,nullptr,nullptr,nullptr};assert(refreshMask(none,winter)==(2|4|8|16)&&refreshMask(none,summer)==(1|2|4|8)); // the league out of season is never fetched
  assert(isCollege(4)&&isBasketball(4)&&!isFootball(4)&&weekLabel(4,Game{})=="");
  std::ifstream f("tests/fixtures/cbb-scoreboard.json");std::string body((std::istreambuf_iterator<char>(f)),std::istreambuf_iterator<char>());JsonDocument d;assert(!deserializeJson(d,body,DeserializationOption::NestingLimit(30)));
  Snapshot top;assert(decodeScores(d,4,"20261110",1790800000,top,"20261108",false,true));assert(top.games.size()==1&&top.games[0].home.abbr=="CONN"&&top.games[0].home.rank==4&&top.games[0].home.conf=="4"); // the unranked game is dropped
  const std::vector<std::string> keep{"2154"};Snapshot mine;assert(decodeScores(d,4,"20261110",1790800000,mine,"20261108",false,true,&keep));assert(mine.games.size()==2); // ... unless a followed team plays in it
  // A followed team outside the Top 25 comes from its conference's board, merged in without duplicates.
  assert(teamConference(4,"275")==7&&teamConference(3,"275")==5&&teamConference(4,"2681")==19&&teamConference(4,"112358")==19&&teamConference(4,"nope")==0&&teamConference(2,"1")==0); // Wisconsin: Big Ten hoops, Big Ten football (CFB id 5)
  {std::ifstream nf("tests/fixtures/cbb-nec-scoreboard.json");std::string nb((std::istreambuf_iterator<char>(nf)),std::istreambuf_iterator<char>());JsonDocument nd;assert(!deserializeJson(nd,nb,DeserializationOption::NestingLimit(30)));
   const std::vector<std::string> liu{"112358"};Snapshot nec;assert(decodeScores(nd,4,"20261110",1790800000,nec,"20261108",false,true,&liu));assert(nec.games.size()==2); // WAG @ #4 CONN (ranked) and LIU's game, not ELMR @ LEM
   Snapshot day=top;addGames(day,nec);assert(day.games.size()==2);int liuGames=0,conn=0;for(auto& g:day.games){if(g.away.abbr=="LIU")liuGames++;if(g.home.abbr=="CONN")conn++;}assert(liuGames==1&&conn==1);
   addGames(day,nec);assert(day.games.size()==2);} // idempotent
  GameDetail det;assert(decodeDetail(d,"401920686",4,det));bool fg=false,pts=false;for(auto& st:det.stats){if(st.label=="FG%")fg=true;if(st.label=="PTS LDR")pts=!st.home.empty();}assert(fg&&pts&&det.homeLine.size()==2&&det.awayHits.empty());
  assert(cbbConferenceId("SEC")=="23"&&cbbConferenceId("Big East")=="4"&&cbbConferenceId("Mid-American")=="14"&&cbbConferenceId("the American")=="62"&&cbbConferenceId("Big Ten")=="7"&&conferenceId(3,"SEC")=="8"&&conferenceId(4,"SEC")=="23");
  assert(leagueIndex("CBB")==4&&leagueIndex("ncaab")==4&&leagueIndex("CFB")==3);
  Snapshot cbb;cbb.league=4;cbb.games=top.games;const Snapshot* fw[5]={nullptr,nullptr,nullptr,nullptr,&cbb};
  const std::string ctx=voiceContext(fw,{{4,"41","UConn Huskies"}},winter);assert(ctx.find("CBB: WAG (away) 41 at CONN (home) 83")!=std::string::npos&&ctx.find("MLB:")==std::string::npos&&ctx.find("UConn Huskies (CBB)")!=std::string::npos);
  auto ask=[&](const char* content){JsonDocument x;deserializeJson(x,std::string("{\"choices\":[{\"message\":{\"content\":\"")+jsonEscape(content)+"\"}}]}");return parseVoiceReply(x,fw);};
  VoiceReply z=ask("{\"heard\":\"follow Gonzaga\",\"action\":\"follow_team\",\"league\":null,\"team\":\"GONZ\",\"team_name\":\"Gonzaga Bulldogs\"}");assert(z.ok&&z.action==VoiceAction::Follow&&z.league==4&&z.teamId=="2250"); // no football team: one match
  VoiceReply duke=ask("{\"heard\":\"follow Duke\",\"action\":\"follow_team\",\"league\":null,\"team\":\"DUKE\",\"team_name\":\"Duke Blue Devils\"}");
  assert(duke.ok&&duke.action==VoiceAction::Answer&&duke.answer=="Which one: Duke football or Duke basketball?");
  VoiceReply hoops=ask("{\"heard\":\"follow Duke basketball\",\"action\":\"follow_team\",\"league\":\"CBB\",\"team\":\"DUKE\",\"team_name\":\"Duke Blue Devils\"}");assert(hoops.ok&&hoops.action==VoiceAction::Follow&&hoops.league==4&&hoops.teamId=="150");
  VoiceReply st=ask("{\"heard\":\"Big East standings\",\"action\":\"open_standings\",\"league\":\"CBB\",\"group\":\"Big East\",\"team\":null,\"answer\":\"ok\"}");assert(st.ok&&st.action==VoiceAction::OpenStandings&&st.league==4&&st.scope=="4");
  VoiceReply uc=ask("{\"heard\":\"UConn score\",\"action\":\"open_game\",\"league\":\"CBB\",\"team\":\"CONN\",\"answer\":\"ok\"}");assert(uc.ok&&uc.action==VoiceAction::OpenGame&&uc.league==4&&uc.gameId=="401920686");}
 {// Pokedex: names as a child says them, the cards, the cries, the voice action.
  JsonDocument ix;deserializeJson(ix,"[[4,\"Charmander\"],[5,\"Charmeleon\"],[25,\"Pikachu\"],[26,\"Raichu\"],[29,\"Nidoran F\"],[32,\"Nidoran M\"],[63,\"Abra\"],[64,\"Kadabra\"],[122,\"Mr. Mime\"],[150,\"Mewtwo\"],[151,\"Mew\"]]");
  const auto dex=decodeDexIndex(ix.as<JsonVariantConst>());assert(dex.size()==11);
  auto num=[&](const char* s){const int i=findPokemon(dex,s);return i<0?-1:dex[i].n;};
  assert(num("Pikachu")==25&&num("show me a pikachu")==25&&num("Mew")==151&&num("mewtwo")==150&&num("tell me about Mewtwo")==150&&num("Kadabra")==64&&num("abra")==63);
  assert(num("Nidoran female")==29&&num("nidoran male")==32&&num("Nidoran F")==29&&num("mister mime")==122&&num("Mr. Mime")==122&&num("number 25")==25&&num("26")==26&&num("charm")==5-1&&num("Togepi")==-1&&num("")==-1&&num("number 200")==-1);
  JsonDocument cd;deserializeJson(cd,"{\"n\":25,\"name\":\"Pikachu\",\"genus\":\"Mouse Pokemon\",\"types\":[\"ELECTRIC\"],\"ht\":\"1'04\\\"\",\"wt\":\"13.2 LB\",\"stats\":[35,55,40,50,50,90],\"flavor\":\"When several of these Pokemon gather, their electricity could build and cause lightning storms.\",\"evo\":\"PIKACHU > RAICHU (THUNDER STONE)\",\"weak\":[[\"GROUND\",2]],\"strong\":[\"WATER\",\"FLYING\"],\"catch\":190,\"catchWord\":\"EASY\",\"legend\":\"\",\"find\":\"VIRIDIAN FOREST\",\"chain\":[[[25,\"\"]],[[26,\"THUNDER STONE\"]]]}");
  DexCard card;assert(decodeDexCard(cd.as<JsonVariantConst>(),card)&&card.n==25&&card.types.size()==1&&card.stats[5]==90&&card.ht=="1'04\""&&dexNumber(card.n)=="#025");
  assert(card.weak.size()==1&&card.weak[0].first=="GROUND"&&card.weak[0].second==2&&card.strong.size()==2&&card.catchRate==190&&card.catchWord=="EASY"&&card.legend.empty()&&card.find=="VIRIDIAN FOREST");
  assert(card.chain.size()==2&&card.chain[0][0].first==25&&card.chain[1][0].second=="THUNDER STONE");
  assert(dexSpeech(card)=="Pikachu, the Mouse Pok\u00e9mon. When several of these Pok\u00e9mon gather, their electricity could build and cause lightning storms.");
  JsonDocument bad;deserializeJson(bad,"{\"n\":3}");assert(!decodeDexCard(bad.as<JsonVariantConst>(),card));
  {// dex.bin's header: two Pokemon, three parts each, packed after a 54-byte header
   std::vector<uint8_t> h={'D','E','X','1',2,0};auto put=[&](uint32_t v){for(int i=0;i<4;i++)h.push_back(v>>(8*i));};
   for(uint32_t at=54,i=0;i<6;i++){put(at);put(10+i);at+=10+i;}
   uint32_t off=0,len=0;assert(dexHeaderSize(2)==54&&dexSlot(h.data(),h.size(),129,1,DEX_CARD,off,len)&&off==54&&len==10);
   assert(dexSlot(h.data(),h.size(),129,2,DEX_CRY,off,len)&&off==114&&len==15);
   assert(!dexSlot(h.data(),h.size(),128,2,DEX_CRY,off,len)&&!dexSlot(h.data(),h.size(),129,3,DEX_CARD,off,len)&&!dexSlot(h.data(),h.size(),129,0,DEX_CARD,off,len)&&!dexSlot(h.data(),h.size(),129,1,3,off,len)&&!dexSlot(h.data(),40,129,1,DEX_CARD,off,len));
   h[3]='2';assert(!dexSlot(h.data(),h.size(),129,1,DEX_CARD,off,len));
   std::vector<uint8_t> ic={'I','C','N','1',2,0,8};for(int i=0;i<16;i++)ic.push_back(i);int s=0;
   assert(dexIcon(ic,2,s)==ic.data()+15&&s==8&&*dexIcon(ic,2,s)==8&&!dexIcon(ic,3,s)&&s==0&&!dexIcon(ic,0,s));ic.pop_back();assert(!dexIcon(ic,2,s));}
  assert(mulawSample(0xFF)==0&&mulawSample(0x7F)==0&&mulawSample(0x00)==-32124&&mulawSample(0x80)==32124&&mulawSample(0xF0)==-mulawSample(0x70));
  const Snapshot* none[5]={nullptr,nullptr,nullptr,nullptr,nullptr};
  auto ask=[&](const char* content){JsonDocument x;deserializeJson(x,std::string("{\"choices\":[{\"message\":{\"content\":\"")+jsonEscape(content)+"\"}}]}");return parseVoiceReply(x,none);};
  VoiceReply pk=ask("{\"heard\":\"tell me about Pikachu\",\"action\":\"open_pokemon\",\"name\":\"Pikachu\",\"answer\":null}");assert(pk.ok&&pk.action==VoiceAction::OpenPokemon&&pk.name=="Pikachu"&&pk.answer.empty());
  VoiceReply ty=ask("{\"heard\":\"what type is Gengar\",\"action\":\"open_pokemon\",\"name\":\"Gengar\",\"answer\":\"Gengar is a Ghost and Poison type.\"}");assert(ty.ok&&ty.name=="Gengar"&&!ty.answer.empty());
  VoiceReply all=ask("{\"heard\":\"open the pokedex\",\"action\":\"open_pokemon\",\"name\":null}");assert(all.ok&&all.action==VoiceAction::OpenPokemon&&all.name.empty());
  assert(voiceSystemPrompt(true).find("open_pokemon")!=std::string::npos&&voiceSystemPrompt(true).find("or a Pokemon!")!=std::string::npos);
  assert(voiceSystemPrompt().find("okemon")==std::string::npos&&voiceSystemPrompt().find("okedex")==std::string::npos&&voiceSystemPrompt().find("the Bible and the weather. Ask")!=std::string::npos);} // switched off (the default), voice does not know it
 std::cout<<"PASS: debounce, hold exclusivity, dates/DST, ESPN normalization, cache roundtrip, malformed response retention, freshness, missing scores, recent-games feed merging, Bible references/layout, weather decoding, game-aware refresh planning, upcoming games, the devotional, and the Pokedex\n";
}
