const R=require('./rules.js'),fs=require('fs');const out=[];
const pad=n=>String(n).padStart(2,'0'), hm=m=>pad(Math.floor(m/60))+':'+pad(m%60);
const a=R.dayNum(2025,12,20),b=R.dayNum(2028,4,10);
const times=[[1080,1140],[1380,60],[0,0],[0,1440],[1430,10]];
for(const spec of fs.readFileSync('specs.txt','utf8').split('\n').slice(0,-1)){
  const k=R.parseDaySpec(spec).kind; out.push(`spec[${spec}] kind=${k==='never'?0:1}`);
  for(const t of times){ const w={from:hm(t[0]),to:t[1]===1440?'24:00':hm(t[1]),dateFrom:'2026-11-03',dateTo:'2027-12-30'}; if(spec) w.days=spec;
    let bits='';for(let z=a;z<=b;z++)for(const m of [0,5,59,61,1079,1100,1139,1140,1385,1435,1439]) bits+=R.winOn(w,m,z)?'1':'0';
    let h=5381n; const M=(1n<<64n); for(const c of bits) h=(h*33n+BigInt(c.charCodeAt(0)))%M; out.push(`  ${t[0]}-${t[1]} ${h}`);}
}
const lines=fs.readFileSync('dates.txt','utf8').split('\n').filter(Boolean);
for(const season of ['a26','b26','a27','b27','b28']) for(const line of lines){const [s1,s2,p]=line.split('|');
  const [f,t]=R.resolveEibiDates(s1,s2,+p,season); out.push(`${season} ${line} -> ${f===null?'-':R.isoDate(f)} ${t===null?'-':R.isoDate(t)}`);}
for(let z=a;z<=b;z+=17){const [y,m,d]=R.islamic(z);out.push(`H ${z} ${y}-${m}-${d}`);}
fs.writeFileSync('js.out',out.join('\n')+'\n');
