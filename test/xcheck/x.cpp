#include <cstdio>
#include <fstream>
#include <string>
#include "calendar.h"
#include "station_table.h"
#include "eibi.h"
using namespace shantyman;
int main(){
  std::ifstream f("specs.txt"); std::string spec;
  int32_t a=daysFromCivil(2025,12,20), b=daysFromCivil(2028,4,10);
  const int times[][2]={{1080,1140},{1380,60},{0,0},{0,1440},{1430,10}};
  while(std::getline(f,spec)){
    DaySpec ds=parseDaySpec(spec);
    printf("spec[%s] kind=%d\n",spec.c_str(),(int)ds.kind==DaySpec::Never?0:1);
    for(auto& t:times){ TimeWindow w((uint16_t)t[0],(uint16_t)(t[1]%1440),ds);
      w.dateFrom = daysFromCivil(2026,11,3); w.dateTo = daysFromCivil(2027,12,30);
      std::string bits;
      for(int32_t z=a;z<=b;z++) for(int m: {0,5,59,61,1079,1100,1139,1140,1385,1435,1439}) { bits += w.contains(m,z)?'1':'0'; }
      unsigned long h=5381; for(char c:bits) h=h*33+c; printf("  %d-%d %lu\n",t[0],t[1],h);
    }
  }
  std::ifstream g("dates.txt"); std::string line;
  for(const char* season: {"a26","b26","a27","b27","b28"}){ g.clear(); g.seekg(0);
    while(std::getline(g,line)){ size_t p1=line.find('|'),p2=line.find('|',p1+1);
      EibiRow r; r.startDate=line.substr(0,p1); r.stopDate=line.substr(p1+1,p2-p1-1); r.persistence=atoi(line.c_str()+p2+1);
      resolveEibiDates(r,season);
      printf("%s %s -> %s %s\n",season,line.c_str(), r.dateFrom==NO_DAY?"-":formatIsoDate(r.dateFrom).c_str(), r.dateTo==NO_DAY?"-":formatIsoDate(r.dateTo).c_str());
    }}
  for(int32_t z=a;z<=b;z+=17){int y,m,d; islamicFromDays(z,y,m,d); printf("H %d %d-%d-%d\n",z,y,m,d);}
}
