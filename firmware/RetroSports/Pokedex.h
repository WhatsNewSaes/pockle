#pragma once
// Pokedex: the first 151 Pokemon from /dex on the data partition (tools/build_pokedex.py).
// The index (number, name) stays in RAM; a card's JSON, plate and cry are read from /dex/dex.bin
// when it opens.
#include <string>
#include <vector>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ArduinoJson.h>
namespace retro {
struct DexEntry { int n=0; std::string name; };
struct DexCard {
 int n=0; std::string name,genus,ht,wt,flavor,evo; std::vector<std::string> types; int stats[6]={0,0,0,0,0,0};
 std::vector<std::pair<std::string,int>> weak; // attacking types that do 2x or 4x, on the Red/Blue chart
 std::vector<std::string> strong;               // types its own types hit for double
 int catchRate=0; std::string catchWord,legend,find; // catch rate 3..255 and its word; LEGENDARY/MYTHICAL; where to find it
 std::vector<std::vector<std::pair<int,std::string>>> chain; // evolution stages of (number, how); empty: does not evolve
 bool valid() const {return n>0;}
};
enum DexPart { DEX_CARD=0, DEX_PLATE=1, DEX_CRY=2 };
inline size_t dexHeaderSize(int count){return 6+(size_t)count*24;}
// Where Pokemon number n's part sits in dex.bin, from the file's header ("DEX1", a uint16 count,
// then per Pokemon three uint32 offset/length pairs, little-endian). False when out of range.
inline bool dexSlot(const uint8_t* head,size_t headLen,size_t fileLen,int n,int part,uint32_t& off,uint32_t& len){
 auto u32=[&](size_t at){return (uint32_t)head[at]|((uint32_t)head[at+1]<<8)|((uint32_t)head[at+2]<<16)|((uint32_t)head[at+3]<<24);};
 if(headLen<6||head[0]!='D'||head[1]!='E'||head[2]!='X'||head[3]!='1'||part<0||part>2)return false;
 const int count=head[4]|(head[5]<<8);if(n<1||n>count||headLen<dexHeaderSize(count))return false;
 const size_t at=6+(size_t)(n-1)*24+(size_t)part*8;off=u32(at);len=u32(at+4);
 return len>0&&off>=dexHeaderSize(count)&&(uint64_t)off+len<=fileLen;
}
// The list's sprite for Pokemon number n from icons.bin ("ICN1", a uint16 count, a uint8 size,
// then size x size 1-bit rows per Pokemon), or null. size is set to the icon's width and height.
inline const uint8_t* dexIcon(const std::vector<uint8_t>& icons,int n,int& size){
 size=0;if(icons.size()<7||icons[0]!='I'||icons[1]!='C'||icons[2]!='N'||icons[3]!='1')return nullptr;
 const int count=icons[4]|(icons[5]<<8),s=icons[6];const size_t each=(size_t)((s+7)/8)*s;
 if(s<1||n<1||n>count||icons.size()<7+each*count)return nullptr;size=s;return icons.data()+7+each*(n-1);
}
static const char* const DEX_STATS[6]={"HP","ATTACK","DEFENSE","SP. ATK","SP. DEF","SPEED"};

inline std::vector<DexEntry> decodeDexIndex(JsonVariantConst root){
 std::vector<DexEntry> out;
 for(JsonArrayConst e:root.as<JsonArrayConst>()){DexEntry d;d.n=e[0]|0;const char* s=e[1].as<const char*>();if(d.n>0&&s){d.name=s;out.push_back(d);}}
 return out;
}
inline bool decodeDexCard(JsonVariantConst j,DexCard& out){
 out=DexCard{};auto str=[&](const char* k){const char* v=j[k].as<const char*>();return std::string(v?v:"");};
 out.n=j["n"]|0;out.name=str("name");out.genus=str("genus");out.ht=str("ht");out.wt=str("wt");out.flavor=str("flavor");out.evo=str("evo");
 for(JsonVariantConst t:j["types"].as<JsonArrayConst>()){const char* v=t.as<const char*>();if(v)out.types.push_back(v);}
 int i=0;for(JsonVariantConst s:j["stats"].as<JsonArrayConst>())if(i<6)out.stats[i++]=s|0;
 for(JsonArrayConst w:j["weak"].as<JsonArrayConst>()){const char* t=w[0].as<const char*>();if(t)out.weak.push_back({t,w[1]|2});}
 for(JsonVariantConst t:j["strong"].as<JsonArrayConst>()){const char* v=t.as<const char*>();if(v)out.strong.push_back(v);}
 out.catchRate=j["catch"]|0;out.catchWord=str("catchWord");out.legend=str("legend");out.find=str("find");
 for(JsonArrayConst st:j["chain"].as<JsonArrayConst>()){std::vector<std::pair<int,std::string>> stage;for(JsonArrayConst e:st){const char* h=e[1].as<const char*>();if((e[0]|0)>0)stage.push_back({e[0]|0,h?h:""});}if(!stage.empty())out.chain.push_back(stage);}
 if(out.name.empty())out.n=0;
 return out.valid();
}
// Letters and digits only, lowercase: "Mr. Mime" and "mister mime" both become "mrmime".
inline std::string dexKey(std::string s){
 for(auto& c:s)c=tolower((unsigned char)c);
 for(const auto& [from,to]:std::vector<std::pair<std::string,std::string>>{{"mister","mr"},{"female","f"},{"girl","f"},{"male","m"},{"boy","m"},{"pokemon",""},{"pokémon",""}})
  for(size_t p;(p=s.find(from))!=std::string::npos;)s.replace(p,from.size(),to);
 std::string k;for(char c:s)if(isalnum((unsigned char)c))k+=c;return k;
}
// The index position for a spoken name or number ("Pikachu", "number 25", "nidoran female"), or -1.
// Exact name first, then the longest name the words contain ("show me a pikachu"), then a name
// the words begin ("charm" is Charmander; at least four letters).
inline int findPokemon(const std::vector<DexEntry>& dex,const std::string& said){
 const std::string k=dexKey(said);if(k.empty())return -1;
 std::string digits;for(char c:k)if(isdigit((unsigned char)c))digits+=c;
 if(!digits.empty()&&digits.size()==k.size()-(k.rfind("number",0)==0?6:0)){const int n=atoi(digits.c_str());for(size_t i=0;i<dex.size();i++)if(dex[i].n==n)return i;return -1;}
 int best=-1;size_t bestLen=0;
 for(size_t i=0;i<dex.size();i++){const std::string n=dexKey(dex[i].name);if(n==k)return i;if(n.size()>bestLen&&k.find(n)!=std::string::npos){best=i;bestLen=n.size();}}
 if(best>=0)return best;
 if(k.size()>=4)for(size_t i=0;i<dex.size();i++)if(dexKey(dex[i].name).rfind(k,0)==0)return i;
 return -1;
}
inline std::string dexNumber(int n){char b[8];snprintf(b,sizeof(b),"#%03d",n);return b;}
// G.711 mu-law byte to 16-bit PCM (the cry files).
inline int16_t mulawSample(uint8_t u){
 u=~u;const int sign=u&0x80,exponent=(u>>4)&7,mantissa=u&0x0f;
 int v=((mantissa<<3)+0x84)<<exponent;v-=0x84;return (int16_t)(sign?-v:v);
}
// What the board says after the cry: the name, the kind, and the Red/Blue entry.
inline std::string dexSpeech(const DexCard& c){
 std::string g=c.genus;const size_t p=g.find("Pokemon");if(p!=std::string::npos)g.replace(p,7,"Pokémon");
 std::string s=c.name+", the "+g+". "+c.flavor;
 for(size_t q;(q=s.find("Pokemon"))!=std::string::npos;)s.replace(q,7,"Pokémon");
 return s;
}
}
