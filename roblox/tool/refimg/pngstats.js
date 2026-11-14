const fs=require('fs'), zlib=require('zlib');
const buf=fs.readFileSync(process.argv[2]);
let p=8,w=0,h=0,bd=0,ct=0,idat=[];
while(p<buf.length){const len=buf.readUInt32BE(p),t=buf.toString('ascii',p+4,p+8),d=buf.subarray(p+8,p+8+len);
 if(t==='IHDR'){w=d.readUInt32BE(0);h=d.readUInt32BE(4);bd=d[8];ct=d[9];}
 if(t==='IDAT')idat.push(d); if(t==='IEND')break; p+=12+len;}
const raw=zlib.inflateSync(Buffer.concat(idat));
const ch=ct===6?4:ct===2?3:1,bpp=ch*(bd/8),stride=w*bpp,out=Buffer.alloc(w*h*bpp);
let pos=0;
for(let y=0;y<h;y++){const f=raw[pos++],line=raw.subarray(pos,pos+stride);pos+=stride;
 const cur=out.subarray(y*stride,(y+1)*stride),prev=y?out.subarray((y-1)*stride,y*stride):Buffer.alloc(stride);
 for(let x=0;x<stride;x++){const a=x>=bpp?cur[x-bpp]:0,b=prev[x],c=x>=bpp?prev[x-bpp]:0;let v=line[x];
  if(f===1)v+=a;else if(f===2)v+=b;else if(f===3)v+=((a+b)>>1);
  else if(f===4){const pa=Math.abs(b-c),pb=Math.abs(a-c),pc=Math.abs(a+b-2*c);v+=(pa<=pb&&pa<=pc)?a:(pb<=pc?b:c);}
  cur[x]=v&255;}}
const hex=(r,g,b)=>'#'+[r,g,b].map(v=>v.toString(16).padStart(2,'0')).join('');
const hist=new Map();
for(let y=0;y<h;y++)for(let x=0;x<w;x++){const i=(y*w+x)*bpp;const k=hex(out[i],out[i+1],out[i+2]);hist.set(k,(hist.get(k)||0)+1);}
const top=[...hist.entries()].sort((a,b)=>b[1]-a[1]).slice(0,14);
console.log('top cores:'); for(const [c,n] of top) console.log('  ',c,n);
// CTA: procura a maior regiao azul/roxo brilhante
let best=null;
for(let y=0;y<h;y++)for(let x=0;x<w;x++){const i=(y*w+x)*bpp,r=out[i],g=out[i+1],b=out[i+2];
 if(b>150&&b>r+30&&b>g+60){const k=[x,y];if(!best)best={minx:x,maxx:x,miny:y,maxy:y,sum:[r,g,b],n:1};
 else{best.minx=Math.min(best.minx,x);best.maxx=Math.max(best.maxx,x);best.miny=Math.min(best.miny,y);best.maxy=Math.max(best.maxy,y);best.sum[0]+=r;best.sum[1]+=g;best.sum[2]+=b;best.n++;}}}
if(best) console.log('regiao CTA bbox', best.minx,best.miny,'->',best.maxx,best.maxy,
  'media', hex(Math.round(best.sum[0]/best.n),Math.round(best.sum[1]/best.n),Math.round(best.sum[2]/best.n)), 'px', best.n);
// verde ONLINE
let gbest=null;
for(let y=0;y<h;y++)for(let x=0;x<w;x++){const i=(y*w+x)*bpp,r=out[i],g=out[i+1],b=out[i+2];
 if(g>140&&g>r+40&&g>b+30){if(!gbest)gbest={n:0,sum:[0,0,0],minx:x,miny:y,maxx:x,maxy:y};gbest.n++;gbest.sum[0]+=r;gbest.sum[1]+=g;gbest.sum[2]+=b;
 gbest.minx=Math.min(gbest.minx,x);gbest.maxx=Math.max(gbest.maxx,x);gbest.miny=Math.min(gbest.miny,y);gbest.maxy=Math.max(gbest.maxy,y);}}
if(gbest) console.log('verde bbox',gbest.minx,gbest.miny,'->',gbest.maxx,gbest.maxy,'media',
 hex(Math.round(gbest.sum[0]/gbest.n),Math.round(gbest.sum[1]/gbest.n),Math.round(gbest.sum[2]/gbest.n)),'px',gbest.n);
