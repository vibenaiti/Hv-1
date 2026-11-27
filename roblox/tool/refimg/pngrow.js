const fs=require('fs'), zlib=require('zlib');
const buf=fs.readFileSync(process.argv[2]);let p=8,w=0,h=0,bd=0,ct=0,idat=[];
while(p<buf.length){const len=buf.readUInt32BE(p),t=buf.toString('ascii',p+4,p+8),d=buf.subarray(p+8,p+8+len);
 if(t==='IHDR'){w=d.readUInt32BE(0);h=d.readUInt32BE(4);bd=d[8];ct=d[9];}
 if(t==='IDAT')idat.push(d); if(t==='IEND')break; p+=12+len;}
const raw=zlib.inflateSync(Buffer.concat(idat));const ch=ct===6?4:ct===2?3:1,bpp=ch*(bd/8),stride=w*bpp,out=Buffer.alloc(w*h*bpp);
let pos=0;for(let y=0;y<h;y++){const f=raw[pos++],line=raw.subarray(pos,pos+stride);pos+=stride;
 const cur=out.subarray(y*stride,(y+1)*stride),prev=y?out.subarray((y-1)*stride,y*stride):Buffer.alloc(stride);
 for(let x=0;x<stride;x++){const a=x>=bpp?cur[x-bpp]:0,b=prev[x],c=x>=bpp?prev[x-bpp]:0;let v=line[x];
  if(f===1)v+=a;else if(f===2)v+=b;else if(f===3)v+=((a+b)>>1);
  else if(f===4){const pa=Math.abs(b-c),pb=Math.abs(a-c),pc=Math.abs(a+b-2*c);v+=(pa<=pb&&pa<=pc)?a:(pb<=pc?b:c);}
  cur[x]=v&255;}}
const hex=(r,g,b)=>'#'+[r,g,b].map(v=>v.toString(16).padStart(2,'0')).join('');
const y=+process.argv[3];let line=[];let last='';
for(let x=0;x<w;x++){const i=(y*w+x)*bpp;const c=hex(out[i],out[i+1],out[i+2]);if(c!==last){line.push(`${x}:${c}`);last=c;}}
console.log('y='+y, line.slice(0,40).join('  '));
