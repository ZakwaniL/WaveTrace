// 桌面元件预览。接收原生 OBJ 或 STEP Worker 的网格，材质不引用外部文件。
(() => {
    'use strict';

    const rad = Math.PI / 180;
    const views = {iso:[34,32], front:[0,0], right:[90,0], top:[0,90]};
    const clamp = (v,lo,hi) => Math.min(hi,Math.max(lo,v));
    const surface = () => document.createElement('canvas');

    function decode(raw, type, count) {
        if (raw instanceof type) {
            if (!raw.length || raw.length > count) throw Error('模型数据过大或格式不正确');
            // 居中缩放会修改坐标，保留原始数组供切换视图后重新加载。
            return type === Float32Array ? raw.slice() : raw;
        }
        if (typeof raw !== 'string' || raw.length > Math.ceil(count * type.BYTES_PER_ELEMENT / 3) * 4)
            throw Error('模型数据过大或格式不正确');
        const str = atob(raw);
        if (!str.length || str.length % type.BYTES_PER_ELEMENT) throw Error('模型数据不完整');
        const bytes = new Uint8Array(str.length);
        for (let i = 0; i < bytes.length; ++i) bytes[i] = str.charCodeAt(i);
        return new type(bytes.buffer);
    }

    function geometry(mesh) {
        const n = mesh?.triangles;
        if (!Number.isInteger(n) || n < 1 || n > 600000) throw Error('模型无有效三角面或超出预览上限');
        const p = decode(mesh.positions,Float32Array,1800000);
        const index = decode(mesh.indices,Uint32Array,n*3);
        const colors = decode(mesh.colors,Uint8Array,n*3);
        if (p.length%3 || index.length !== n*3 || colors.length !== n*3) throw Error('模型网格不完整');

        // 原文件可能远离坐标原点。先用双精度计算包围盒，居中后再投影。
        const low = [Infinity,Infinity,Infinity], high = low.map(x => -x);
        for (const i of index) {
            if (i*3 >= p.length) throw Error('模型顶点索引越界');
            for (let j=0;j<3;j++) {
                const v=p[i*3+j];
                if (!Number.isFinite(v)) throw Error('模型坐标无效');
                low[j]=Math.min(low[j],v);
                high[j]=Math.max(high[j],v);
            }
        }
        const extent = high.map((x,i) => x-low[i]), size=Math.max(...extent);
        if (!size) throw Error('模型尺寸无效');
        const middle=low.map((x,i)=>x+extent[i]/2);
        for (let i=0;i<p.length;i++) p[i]=(p[i]-middle[i%3])/size;
        const normals=new Float32Array(n*3);
        let valid=0;
        for (let i=0;i<index.length;i+=3) {
            const a=index[i]*3, b=index[i+1]*3, c=index[i+2]*3;
            const u=p[b]-p[a], v=p[b+1]-p[a+1], w=p[b+2]-p[a+2];
            const r=p[c]-p[a], s=p[c+1]-p[a+1], t=p[c+2]-p[a+2];
            const x=v*t-w*s, y=w*r-u*t, z=u*s-v*r;
            const len=Math.sqrt(x*x+y*y+z*z);
            if (!len) continue;
            normals[i]=x/len; normals[i+1]=y/len; normals[i+2]=z/len;
            valid++;
        }
        if (!valid) throw Error('模型没有可绘制的三角面');
        return {p,index,colors,normals,span:extent.map(x=>x/size)};
    }

    // 相机坐标，Z 朝向观察者。无背面剔除，兼容法线朝向不统一的 OBJ。
    function basis(yaw,pitch) {
        const c=Math.cos(yaw),s=Math.sin(yaw),u=Math.cos(pitch),v=Math.sin(pitch);
        return [c,s,0, -s*v,c*v,u, s*u,-c*u,v];
    }

    const vertexSource=`
        attribute vec3 position, normal, color;
        uniform vec3 right, up, eye;
        uniform vec4 viewport;
        varying lowp vec3 shade;
        vec3 rotate(vec3 p) { return vec3(dot(right,p),dot(up,p),dot(eye,p)); }
        void main() {
            vec3 p=rotate(position);
            gl_Position=vec4(p.xy*viewport.xy+viewport.zw,-p.z,1.0);
            vec3 n=rotate(normal);
            if(n.z<0.0) n=-n;
            float key=max(0.,dot(n,vec3(-0.46,0.68,0.57)));
            float fill=max(0.,dot(n,vec3(0.83,0.27,0.48)));
            float shine=pow(max(0.,dot(n,vec3(-0.25,0.39,0.886))),26.);
            float rim=(1.-n.z)*(1.-n.z);
            float light=0.49+0.48*key+0.22*fill+0.13*n.z;
            float sky=0.10*p.y-0.065*p.x+0.025*p.z;
            shade=color*light+vec3(0.82,0.90,1.)*(0.05+0.09*rim+sky)+0.16*shine;
        }`;
    const fragmentSource=`
        precision mediump float;
        varying lowp vec3 shade;
        void main() { gl_FragColor=vec4(shade,1.); }`;

    function gpu({p,index,colors,normals}, invalidate) {
        const canvas=surface();
        let gl;
        try { gl=canvas.getContext('webgl',{antialias:true,alpha:true,depth:true}); }
        catch { return null; }
        if (!gl) return null;
        const program=gl.createProgram(), buffer=gl.createBuffer();
        const dispose = () => {
            canvas.removeEventListener('webglcontextlost',invalidate);
            gl.deleteBuffer(buffer); gl.deleteProgram(program);
            gl.getExtension('WEBGL_lose_context')?.loseContext();
        };
        try {
            for (const [type,source] of [[gl.VERTEX_SHADER,vertexSource],[gl.FRAGMENT_SHADER,fragmentSource]]) {
                const shader=gl.createShader(type);
                gl.shaderSource(shader,source); gl.compileShader(shader);
                gl.attachShader(program,shader); gl.deleteShader(shader);
            }
            gl.linkProgram(program);
            if (!gl.getProgramParameter(program,gl.LINK_STATUS)) throw Error('着色器不可用');
            gl.useProgram(program);
            // 每个三角面共用法线和材质。将二者压缩为字节以限制显存占用。
            const stride=20, data=new ArrayBuffer(stride*index.length);
            const xyz=new Float32Array(data), norm=new Int8Array(data), rgb=new Uint8Array(data);
            for (let i=0;i<index.length;i++) {
                const vertex=index[i]*3, face=i-i%3;
                for (let j=0;j<3;j++) {
                    xyz[i*5+j]=p[vertex+j];
                    norm[i*stride+12+j]=Math.round(normals[face+j]*127);
                    rgb[i*stride+16+j]=colors[face+j];
                }
            }
            gl.bindBuffer(gl.ARRAY_BUFFER,buffer);
            gl.bufferData(gl.ARRAY_BUFFER,data,gl.STATIC_DRAW);
            if (gl.getError() !== gl.NO_ERROR) throw Error('显存不足');
            for (const [name,type,offset] of [['position',gl.FLOAT,0],['normal',gl.BYTE,12],['color',gl.UNSIGNED_BYTE,16]]) {
                const a=gl.getAttribLocation(program,name);
                gl.vertexAttribPointer(a,3,type,type!==gl.FLOAT,stride,offset);
                gl.enableVertexAttribArray(a);
            }
            const loc=name=>gl.getUniformLocation(program,name);
            const [right,up,eye,viewport]=['right','up','eye','viewport'].map(loc);
            gl.enable(gl.DEPTH_TEST);
            canvas.addEventListener('webglcontextlost',invalidate);
            return {dispose, draw(w,h,x,y,k,m) {
                if (canvas.width!==w || canvas.height!==h) { canvas.width=w; canvas.height=h; }
                if (gl.isContextLost() || gl.drawingBufferWidth!==w || gl.drawingBufferHeight!==h) return null;
                gl.viewport(0,0,w,h);
                gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
                gl.uniform3f(right,m[0],m[1],m[2]);
                gl.uniform3f(up,m[3],m[4],m[5]);
                gl.uniform3f(eye,m[6],m[7],m[8]);
                gl.uniform4f(viewport,2*k/w,2*k/h,2*x/w-1,1-2*y/h);
                gl.drawArrays(gl.TRIANGLES,0,index.length);
                return canvas;
            }};
        } catch {
            dispose();
            return null;
        }
    }

    // 禁用硬件加速时，逐行填充三角面。每个像素做深度测试，保留交叠引脚的遮挡关系。
    function software({p,index,colors,normals}) {
        const canvas=surface(), ctx=canvas.getContext('2d');
        const vertices=new Float32Array(p.length);
        let pixels,depth;
        return {software:true, dispose() {}, draw(w,h,x,y,k,m) {
            if (!pixels || canvas.width!==w || canvas.height!==h) {
                canvas.width=w; canvas.height=h;
                pixels=ctx.createImageData(w,h);
                depth=new Float32Array(w*h);
            }
            pixels.data.fill(0);
            depth.fill(-Infinity);
            const v=vertices, out=pixels.data;
            for (let i=0;i<p.length;i+=3) {
                const a=p[i],b=p[i+1],c=p[i+2];
                v[i]=x+k*(a*m[0]+b*m[1]+c*m[2]);
                v[i+1]=y-k*(a*m[3]+b*m[4]+c*m[5]);
                v[i+2]=a*m[6]+b*m[7]+c*m[8];
            }
            const budget=24000000;
            let work=0;
            for (let i=0;i<index.length;i+=3) {
                let a=index[i]*3, b=index[i+1]*3, c=index[i+2]*3;
                if (v[a+1]>v[b+1]) {const t=a;a=b;b=t;}
                if (v[b+1]>v[c+1]) {const t=b;b=c;c=t;}
                if (v[a+1]>v[b+1]) {const t=a;a=b;b=t;}
                const y0=v[a+1],y1=v[b+1],y2=v[c+1];
                const first=Math.max(0,Math.ceil(y0-0.5)), end=Math.min(h,Math.ceil(y2-0.5));
                if (first>=end) continue;
                const x0=v[a],x1=v[b],x2=v[c];
                if (Math.max(x0,x1,x2)<0 || Math.min(x0,x1,x2)>=w) continue;
                const long=(x2-x0)/(y2-y0), side=x1-x0-(y1-y0)*long;
                if (!side) continue;
                const upper=y1>y0?(x1-x0)/(y1-y0):0, lower=y2>y1?(x2-x1)/(y2-y1):0;
                const z0=v[a+2], along=(v[c+2]-z0)/(y2-y0), across=(v[b+2]-z0-(y1-y0)*along)/side;
                const nx=normals[i],ny=normals[i+1],nz=normals[i+2];
                const z=nx*m[6]+ny*m[7]+nz*m[8], sign=z<0?-1:1;
                const u=(nx*m[0]+ny*m[1]+nz*m[2])*sign;
                const t=(nx*m[3]+ny*m[4]+nz*m[5])*sign, l=Math.abs(z);
                const light=0.49+0.48*Math.max(0,-0.46*u+0.68*t+0.57*l)
                    +0.22*Math.max(0,0.83*u+0.27*t+0.48*l)+0.13*l;
                const rim=255*(0.05+0.09*(1-l)**2);
                const shine=41*Math.max(0,-0.25*u+0.39*t+0.886*l)**26;
                const red=colors[i]*light+shine, green=colors[i+1]*light+shine, blue=colors[i+2]*light+shine;
                for (let row=first;row<end;row++) {
                    const r=row+0.5;
                    const left=x0+(r-y0)*long, right=r<y1?x0+(r-y0)*upper:x1+(r-y1)*lower;
                    const from=Math.max(0,Math.ceil(Math.min(left,right)-0.5));
                    const to=Math.min(w,Math.ceil(Math.max(left,right)-0.5));
                    work+=Math.max(0,to-from)+1;
                    if (work>budget) throw Error('模型过于复杂，请启用硬件加速后预览');
                    let zc=z0+(r-y0)*along+(from+0.5-left)*across;
                    const base=rim+255*(0.10*(y-r)-0.065*(0.5-x))/k;
                    for (let j=row*w+from,limit=row*w+to;j<limit;j++,zc+=across) {
                        if (zc<depth[j]) continue;
                        depth[j]=zc;
                        const s=j*4, sky=base-255*0.065*(j-row*w)/k+255*0.025*zc;
                        out[s]=red+0.82*sky; out[s+1]=green+0.90*sky; out[s+2]=blue+sky; out[s+3]=255;
                    }
                }
            }
            ctx.putImageData(pixels,0,0);
            return canvas;
        }};
    }

    // 在模型局部 XY 平面预计算一次接触阴影。旋转时只改变投影矩阵。
    function contactShadow(renderer,span) {
        const side=256, k=150, canvas=surface();
        canvas.width=canvas.height=side;
        const ctx=canvas.getContext('2d');
        const top=renderer.draw(side,side,side/2+0.08*k*span[2],side/2+0.05*k*span[2],
            k,[1,0,0.16,0,1,-0.10,0,0,1]);
        if (!top) return null;
        ctx.shadowColor='rgba(16,24,42,0.9)';
        ctx.shadowBlur=8;
        ctx.shadowOffsetX=side;
        ctx.drawImage(top,-side,0);
        return {canvas,extent:side/k};
    }

    function compass(ctx,m,h,dark) {
        const center=44, radius=22;
        const colors=dark?['#ff8282','#55ceab','#76b5ff']:['#d94555','#038d6d','#216ed6'];
        ctx.save();
        ctx.translate(center,h-center);
        ctx.lineWidth=1.8; ctx.lineCap='round';
        ctx.textAlign='center'; ctx.textBaseline='middle';
        ctx.font='600 11px system-ui';
        for (const i of [0,1,2].sort((a,b)=>m[a+6]-m[b+6])) {
            const x=m[i], y=-m[i+3];
            if (x*x+y*y<0.12) continue;
            ctx.strokeStyle=ctx.fillStyle=colors[i];
            ctx.beginPath(); ctx.moveTo(0,0); ctx.lineTo(x*radius,y*radius); ctx.stroke();
            ctx.beginPath(); ctx.arc(x*radius,y*radius,2.4,0,Math.PI*2); ctx.fill();
            ctx.fillText('XYZ'[i],x*(radius+10),y*(radius+10));
        }
        ctx.fillStyle=dark?'#e1e5ed':'#657080';
        ctx.beginPath(); ctx.arc(0,0,3,0,Math.PI*2); ctx.fill();
        ctx.restore();
    }

    window.EdaModel=class EdaModel {
        constructor(canvas,onInfo=()=>{}) {
            this.canvas=canvas;
            this.ctx=canvas.getContext('2d');
            this.info=onInfo;
            this.events=new AbortController();
            this.previous={cursor:canvas.style.cursor,touchAction:canvas.style.touchAction};
            canvas.style.cursor='grab';
            canvas.style.touchAction='none';
            this.bind();
            this.appearance=new MutationObserver(()=>this.schedule());
            this.appearance.observe(document.documentElement,{attributes:true,attributeFilter:['class','data-design']});
            this.yaw=views.iso[0]*rad; this.pitch=views.iso[1]*rad;
            this.fit();
        }

        load(mesh) {
            const data=geometry(mesh);
            this.renderer?.dispose();
            this.data=data;
            this.shadow=null;
            this.renderer=gpu(data,()=>this.schedule()) || software(data);
            if (data.index.length<=300000 && data.span[2]>0.001) {
                try { this.shadow=contactShadow(this.renderer,data.span); }
                catch { /* 阴影不可用时仍保留主模型。 */ }
            }
            this.view('iso');
        }

        fit() {
            this.dx=this.dy=0;
            this.scale=1;
            this.resize();
        }

        view(name) {
            if (!Object.hasOwn(views,name)) return;
            const [yaw,pitch]=views[name];
            this.yaw=yaw*rad; this.pitch=pitch*rad;
            this.fit();
        }

        resize() {
            const w=this.canvas.clientWidth, h=this.canvas.clientHeight;
            if (!w || !h) return;
            this.w=w; this.h=h;
            if (this.data) {
                const m=basis(this.yaw,this.pitch);
                const extent=j=>this.data.span.reduce((s,value,i)=>s+Math.abs(m[j+i])*value,0);
                this.unit=0.76*Math.min(w/Math.max(0.07,extent(0)),h/Math.max(0.07,extent(3)));
                this.schedule();
            }
        }

        zoom(factor,x=0,y=0) {
            if (!Number.isFinite(factor) || factor<=0) return;
            const scale=clamp(this.scale*factor,0.1,32);
            this.dx=x+(this.dx-x)*scale/this.scale;
            this.dy=y+(this.dy-y)*scale/this.scale;
            this.scale=scale;
            this.schedule();
        }

        bind() {
            const canvas=this.canvas;
            const on=(name,handler)=>canvas.addEventListener(name,handler,{signal:this.events.signal,passive:false});
            const rotate=(x,y)=>{
                this.yaw-=x*0.009;
                this.pitch=clamp(this.pitch+y*0.009,-Math.PI/2,Math.PI/2);
            };
            on('pointerdown',e=>{
                if (this.drag || e.button>2) return;
                canvas.setPointerCapture(e.pointerId);
                this.drag={x:e.clientX,y:e.clientY,pan:e.button!==0||e.shiftKey,id:e.pointerId};
                canvas.style.cursor=this.drag.pan?'move':'grabbing';
            });
            on('pointermove',e=>{
                const d=this.drag;
                if (!d || d.id!==e.pointerId) return;
                const x=e.clientX-d.x, y=e.clientY-d.y;
                d.x=e.clientX; d.y=e.clientY;
                if (d.pan) { this.dx+=x; this.dy+=y; }
                else rotate(x,y);
                this.schedule();
            });
            on('lostpointercapture',e=>{
                if (this.drag?.id!==e.pointerId) return;
                this.drag=null;
                canvas.style.cursor='grab';
                this.schedule();
            });
            on('contextmenu',e=>e.preventDefault());
            on('dblclick',()=>this.view('iso'));
            on('wheel',e=>{
                e.preventDefault();
                const rect=canvas.getBoundingClientRect();
                const by=e.deltaY*(e.deltaMode===1?16:e.deltaMode===2?rect.height:1);
                this.zoom(Math.exp(clamp(-by*0.0016,-0.65,0.65)),
                    e.clientX-rect.left-rect.width/2,e.clientY-rect.top-rect.height/2);
            });
            on('keydown',e=>{
                if (e.ctrlKey || e.metaKey || e.altKey) return;
                if (e.key==='Home') this.view('iso');
                else if (e.key==='+' || e.key==='=') this.zoom(1.2);
                else if (e.key==='-') this.zoom(1/1.2);
                else if (['ArrowUp','ArrowDown','ArrowLeft','ArrowRight'].includes(e.key)) {
                    const x=20*((e.key==='ArrowRight')-(e.key==='ArrowLeft'));
                    const y=20*((e.key==='ArrowDown')-(e.key==='ArrowUp'));
                    if (e.shiftKey) { this.dx+=x; this.dy+=y; }
                    else rotate(x,y);
                    this.schedule();
                } else return;
                e.preventDefault();
            });
        }

        schedule() {
            if (!this.frame && this.renderer && this.unit)
                this.frame=requestAnimationFrame(()=>{
                    this.frame=0;
                    try { this.draw(); }
                    catch (err) { this.info(err.message || '无法绘制模型'); }
                });
        }

        draw() {
            const {w,h,ctx,canvas}=this;
            const m=basis(this.yaw,this.pitch), x=w/2+this.dx, y=h/2+this.dy;
            const dark=!document.documentElement.classList.contains('light');
            const k=this.unit*this.scale;
            const d=Math.min(devicePixelRatio||1,2.5,Math.sqrt(3200000/(w*h)));
            const width=Math.max(1,Math.round(w*d)), height=Math.max(1,Math.round(h*d));
            if (canvas.width!==width || canvas.height!==height) { canvas.width=width; canvas.height=height; }
            ctx.setTransform(d,0,0,d,0,0);
            ctx.clearRect(0,0,w+1,h+1);
            if (this.shadow && m[8]>0.05) {
                const s=this.shadow.extent*k;
                ctx.save();
                ctx.globalAlpha=(dark?0.5:0.19)*Math.min(1,m[8]*3);
                ctx.transform(m[0],-m[3],-m[1],m[4],x,y+k*m[5]*this.data.span[2]/2);
                ctx.drawImage(this.shadow.canvas,-s/2,-s/2,s,s);
                ctx.restore();
            }
            let image;
            if (!this.renderer.software) {
                image=this.renderer.draw(width,height,x*d,y*d,k*d,m);
                if (!image) {
                    this.renderer.dispose();
                    this.renderer=software(this.data);
                }
            }
            if (!image) {
                const ratio=Math.min(this.drag?1:Math.max(1.5,d),Math.sqrt((this.drag?350000:1600000)/(w*h)));
                image=this.renderer.draw(Math.max(1,Math.round(w*ratio)),Math.max(1,Math.round(h*ratio)),
                    x*ratio,y*ratio,k*ratio,m);
            }
            ctx.drawImage(image,0,0,w,h);
            if (w>=230 && h>=160) compass(ctx,m,h,dark);
        }

        destroy() {
            this.events.abort();
            this.appearance.disconnect();
            cancelAnimationFrame(this.frame);
            this.renderer?.dispose();
            this.data=this.renderer=this.shadow=null;
            Object.assign(this.canvas.style,this.previous);
            this.ctx.clearRect(0,0,this.w+1,this.h+1);
        }
    };
})();
