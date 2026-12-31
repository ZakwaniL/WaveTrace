// 直接绘制导出器使用的 Part 几何。模型坐标以 mm 为单位，Y 向上，角度逆时针。
(() => {
    'use strict';
    const TAU = 2 * Math.PI, RAD = Math.PI / 180;
    const valid = p => Array.isArray(p) && Number.isFinite(p[0]) && Number.isFinite(p[1]);
    const clamp = (v,min,max) => Math.min(max, Math.max(min,v));
    const mm = n => Number(n.toFixed(4)).toString();
    const turn = a => (a % TAU + TAU) % TAU;
    const textOf = s => String(s ?? '').slice(0,160);
    const font = 'system-ui, "Microsoft YaHei UI", sans-serif';
    const shapeName = {rect:'矩形', roundrect:'圆角矩形', circle:'圆形', oval:'椭圆形', custom:'异形'};
    const pinName = {IN:'输入', OUT:'输出', BI:'双向', PWR:'电源', PASSIVE:'无源'};
    const themes = {
        light: {
            dot:'#d5dce6', ink:'#283949', muted:'#677889', paper:'#fdfdfe',
            body:'#2458a5', fill:'#e4efff', pin:'#007560', label:'#243f5c',
            silk:'#364354', backSilk:'#876598', fab:'#668db1', edge:'#03896a', paste:'#42ae9e',
            top:'#efb459', bottom:'#75b6f0', ring:'#9a5c0b', backRing:'#346394',
            padText:'#493311', hole:'#fdfdfe', focus:'#0065dc'
        },
        dark: {
            dot:'#373f4d', ink:'#edf1f7', muted:'#b2bece', paper:'#1e1e21',
            body:'#9dc6ff', fill:'#243954', pin:'#69d8bf', label:'#e3edff',
            silk:'#e2e9f2', backSilk:'#cc9ce2', fab:'#719cbc', edge:'#6ce3bb', paste:'#68d7c8',
            top:'#f3bc67', bottom:'#89c4fb', ring:'#ffc978', backRing:'#addcff',
            padText:'#37280d', hole:'#1e1e21', focus:'#61aaff'
        }
    };

    // 不能只算三个输入点的包围盒，长弧会越过端点。退化的三点沿用折线。
    function arc(path, [a,b,c], include) {
        const x = b[0]-a[0], y = b[1]-a[1], u = c[0]-a[0], v = c[1]-a[1];
        const d = 2*(x*v - y*u);
        if (Math.abs(d) < 1e-10) return false;
        const p = x*x + y*y, q = u*u + v*v;
        const cx = a[0] + (p*v - q*y)/d, cy = a[1] + (q*x - p*u)/d;
        const r = Math.hypot(cx-a[0],cy-a[1]);
        if (!Number.isFinite(r) || r > 1e6) return false;
        const angle = ([px,py]) => Math.atan2(py-cy,px-cx);
        const start = angle(a), end = angle(c);
        const sign = turn(angle(b) - start) > turn(end - start) ? -1 : 1;
        path.arc(cx,cy,r,start,end,sign < 0);
        for (let i=0; i<4; ++i) {
            const t = i*Math.PI/2;
            if (turn(sign*(t-start)) <= turn(sign*(end-start)))
                include(cx+r*Math.cos(t), cy+r*Math.sin(t));
        }
        return true;
    }

    function pathOf(g, include) {
        const pts = g.points;
        if (!pts?.length || !pts.every(valid)) return null;
        const path = new Path2D();
        const [[x,y],[x1,y1]=[x,y]] = pts;
        if (g.kind === 'circle') {
            const r = Math.hypot(x1-x,y1-y);
            include(x-r,y-r); include(x+r,y+r);
            path.arc(x,y,r,0,TAU);
        } else {
            for (const [px,py] of pts) include(px,py);
            if (g.kind === 'rect') path.rect(x,y,x1-x,y1-y);
            else if (g.kind !== 'arc' || pts.length !== 3 || !arc(path,pts,include)) {
                path.moveTo(x,y);
                for (let i=1; i<pts.length; ++i) path.lineTo(...pts[i]);
                if (g.kind === 'polygon' || g.filled) path.closePath();
            }
        }
        return path;
    }

    function padShape(w,h,r) {
        const path = new Path2D();
        const x = w/2, y = h/2;
        r = clamp(r,0,Math.min(x,y));
        if (!r) path.rect(-x,-y,w,h);
        else if (r===x && r===y) path.arc(0,0,r,0,TAU);
        else {
            path.moveTo(-x+r,-y);
            path.arcTo(x,-y,x,y,r);
            path.arcTo(x,y,-x,y,r);
            path.arcTo(-x,y,-x,-y,r);
            path.arcTo(-x,-y,x,-y,r);
            path.closePath();
        }
        return path;
    }

    // 同侧的密集引脚应整体缩小标签，避免只隔行显示而产生编号错觉。
    function measurePitch(items) {
        const groups=new Map();
        for (const v of items) {
            const horizontal=Math.abs(v.c)>.99999, vertical=Math.abs(v.s)>.99999;
            if (!horizontal && !vertical) continue;
            const key=(horizontal?'x':'y')+mm(horizontal?v.x:v.y);
            if (!groups.has(key)) groups.set(key,[]);
            groups.get(key).push(horizontal?v.y:v.x);
            v.group=key;
        }
        for (const [key,coords] of groups) {
            coords.sort((a,b)=>a-b);
            let pitch=Infinity;
            for (let i=1; i<coords.length; ++i) {
                const step=coords[i]-coords[i-1];
                if (step>.001 && step<pitch) pitch=step;
            }
            groups.set(key,pitch);
        }
        for (const v of items) v.pitch=groups.get(v.group) || Infinity;
    }

    function buildScene(part, board, unit) {
        let left=Infinity, right=-Infinity, top=-Infinity, bottom=Infinity;
        const include = (x,y) => {
            left = Math.min(left,x); right = Math.max(right,x);
            bottom = Math.min(bottom,y); top = Math.max(top,y);
        };
        const items = [], lines = [], texts = [];
        const graphics = board ? part.footprintGraphics : part.symbolGraphics;
        for (const g of graphics || []) {
            if (!board && g.unit && g.unit !== unit) continue;
            if (g.kind === 'text') {
                if (!g.text || !valid(g.points?.[0])) continue;
                include(...g.points[0]);
                texts.push(g);
                continue;
            }
            const path = pathOf(g,include);
            if (path) lines.push({path,g});
        }
        for (const item of (board ? part.pads : part.pins) || []) {
            if (!valid(item.pos)) continue;
            const [x,y] = item.pos, a = ((item.angle || 0)%360)*RAD;
            const c = Math.cos(a), s = Math.sin(a);
            if (!board) {
                if (item.unit && item.unit !== unit) continue;
                const len = Math.max(0,item.length || 0);
                include(x,y); include(x+c*len,y+s*len);
                items.push({item,x,y,a,c,s,len});
                continue;
            }
            const w = item.width, h = item.height;
            if (!(w > 0 && h > 0)) continue;
            const dx = item.drillX || item.drillY || 0, dy = item.drillY || dx;
            const drill = dx > 0 && dy > 0 ? padShape(dx,dy,Math.max(dx,dy)) : null;
            const rotated = (u,v) => include(x+c*u-s*v,y+s*u+c*v);
            let path;
            if (item.shape === 'custom' && item.polygon?.length >= 3) {
                path = pathOf({kind:'polygon',points:item.polygon},rotated);
                if (!path) continue;
            } else {
                const r = item.shape === 'roundrect' ? item.radius || 0 :
                    item.shape === 'circle' || item.shape === 'oval' ? Math.max(w,h) : 0;
                path = padShape(w,h,r);
                for (const u of [-w/2,w/2]) for (const v of [-h/2,h/2]) rotated(u,v);
            }
            items.push({item,x,y,a,c,s,w,h,path,drill,dx,dy});
        }
        if (board) items.sort((a,b) => Number(b.item.layer===2)-Number(a.item.layer===2));
        else measurePitch(items);
        if (!Number.isFinite(left+right+top+bottom)) left=right=top=bottom=0;
        const discrete=!board && items.length<=4 && !lines.some(({g})=>g.kind==='rect');
        return {items,lines,texts,discrete,cx:(left+right)/2,cy:(bottom+top)/2,
                width:Math.max(.1,right-left),height:Math.max(.1,top-bottom)};
    }

    // 仅避让自动生成的引脚和焊盘标签，元件原图中的文字仍按原坐标绘制。
    class Labels {
        constructor(ctx,width,height) {
            this.ctx=ctx; this.w=width; this.h=height; this.cells=new Map();
        }
        draw(str,x,y,size,fill,angle=0,align='center') {
            if (!str || str==='~' || size<8 || x<0 || x>this.w || y<0 || y>this.h) return;
            const ctx = this.ctx;
            ctx.font = '550 '+size+'px '+font;
            const w = ctx.measureText(str).width;
            const c = Math.cos(angle), s = Math.sin(angle);
            const delta = align==='left' ? w/2 : align==='right' ? -w/2 : 0;
            const dx = (Math.abs(w*c)+Math.abs(size*s))/2+.4;
            const dy = (Math.abs(w*s)+Math.abs(size*c))/2+.4;
            const l=x+c*delta-dx, r=x+c*delta+dx, t=y+s*delta-dy, b=y+s*delta+dy;
            if (l<1 || r>this.w-1 || t<1 || b>this.h-1) return;
            const keys = [];
            for (let i=Math.floor(l/48); i<=Math.floor(r/48); ++i) {
                for (let j=Math.floor(t/48); j<=Math.floor(b/48); ++j) {
                    const id = i+','+j;
                    const cells = this.cells.get(id);
                    if (cells?.some(k=>k.l<r && k.r>l && k.t<b && k.b>t)) return;
                    keys.push(id);
                }
            }
            for (const key of keys) {
                if (!this.cells.has(key)) this.cells.set(key,[]);
                this.cells.get(key).push({l,r,t,b});
            }
            ctx.save();
            ctx.translate(x,y); ctx.rotate(angle);
            ctx.fillStyle=fill; ctx.textAlign=align; ctx.textBaseline='middle';
            ctx.fillText(str,0,0);
            ctx.restore();
        }
    }

    function itemDescription(v, board) {
        const p = v.item, pos = 'X '+mm(v.x)+' · Y '+mm(v.y)+' mm';
        if (!board) return ['引脚 '+textOf(p.number), p.name==='~'?'':textOf(p.name),
                            p.type==='UNDEFINED'?'':pinName[p.type] || textOf(p.type),
                            p.hidden?'隐藏引脚':'',pos].filter(Boolean).join('   ·   ');
        const layer = v.drill ? (p.plated===false?'非金属化孔':'通孔') : p.layer===2?'底层':'顶层';
        const hole = !v.drill?'':v.dx===v.dy?'孔径 '+mm(v.dx)+' mm':'槽孔 '+mm(v.dx)+' × '+mm(v.dy)+' mm';
        return [p.number?'焊盘 '+textOf(p.number):'', layer, shapeName[p.shape],
            mm(v.w)+' × '+mm(v.h)+' mm', hole, pos].filter(Boolean).join('   ·   ');
    }

    window.EdaDrawing = class EdaDrawing {
        constructor(canvas,onInfo) {
            this.canvas=canvas;
            this.ctx=canvas.getContext('2d');
            this.info=onInfo || (()=>{});
            this.labels=true;
            this.unit=1;
            this.zoomLevel=1;
            this.frame=0;
            this.listeners = new AbortController();
            this.themeObserver = new MutationObserver(()=>this.repaint());
            this.themeObserver.observe(document.documentElement,{attributes:true,attributeFilter:['class','data-design']});
            this.bind();
        }
        load(kind,data) {
            this.board = kind==='footprint';
            this.data=data || {};
            this.unit=1;
            this.rebuild();
        }
        setUnit(n) {
            if (!this.data || this.board) return;
            this.unit=clamp(Math.trunc(+n || 1),1,this.data.units || 1);
            this.rebuild();
        }
        setLabels(on) {
            this.labels=!!on;
            this.repaint();
        }
        rebuild() {
            this.hover=this.selected=this.drag=null;
            this.info('');
            this.scene=buildScene(this.data,this.board,this.unit);
            this.fit();
        }
        destroy() {
            this.listeners.abort();
            this.themeObserver.disconnect();
            cancelAnimationFrame(this.frame);
            this.canvas.style.cursor=this.oldCursor;
            this.canvas.style.touchAction=this.oldTouch;
            this.scene=this.data=this.drag=this.hover=this.selected=null;
        }
        fit() {
            if (!this.scene) return;
            this.cx=this.scene.cx; this.cy=this.scene.cy;
            this.zoomLevel=1;
            this.resize();
        }
        resize() {
            if (!this.scene) return;
            const w=this.canvas.clientWidth, h=this.canvas.clientHeight;
            if (!w || !h) return;
            this.w=w; this.h=h;
            this.dpr=Math.min(devicePixelRatio || 1,3,8192/Math.max(w,h));
            const pw=Math.round(w*this.dpr), ph=Math.round(h*this.dpr);
            if (this.canvas.width!==pw || this.canvas.height!==ph) {
                this.canvas.width=pw;
                this.canvas.height=ph;
            }
            const gutter=Math.min(this.board?40:32,Math.min(w,h)*.12);
            this.base=Math.min((w-2*gutter)/this.scene.width, (h-2*gutter)/this.scene.height);
            this.repaint();
        }
        get scale() { return this.zoomLevel*this.base; }
        zoom(factor,x=this.w/2,y=this.h/2) {
            if (!this.scene || !this.scale || !(factor>0)) return;
            const old=this.scale;
            this.zoomLevel=clamp(this.zoomLevel*factor,.3,128);
            this.cx+=(x-this.w/2)*(1/old-1/this.scale);
            this.cy-=(y-this.h/2)*(1/old-1/this.scale);
            this.repaint();
        }
        repaint() {
            if (!this.scene || !this.scale || this.frame) return;
            this.frame=requestAnimationFrame(()=>{
                this.frame=0;
                this.draw();
            });
        }
        hit(px,py) {
            const xx=this.cx+(px-this.w/2)/this.scale, yy=this.cy-(py-this.h/2)/this.scale;
            const tolerance=6/this.scale;
            let closest=null, best=tolerance;
            const items=this.scene.items;
            for (let i=items.length-1; i>=0; --i) {
                const v=items[i], dx=xx-v.x, dy=yy-v.y;
                const x=v.c*dx+v.s*dy, y=-v.s*dx+v.c*dy;
                if (this.board) {
                    if (v.item.shape!=='custom' && (Math.abs(x)>v.w/2 || Math.abs(y)>v.h/2)) continue;
                    if (this.ctx.isPointInPath(v.path,x,y)) return v;
                } else {
                    const d=Math.hypot(x-clamp(x,0,v.len),y);
                    if (d<best) { closest=v; best=d; }
                }
            }
            return closest;
        }
        bind() {
            const canvas=this.canvas;
            this.oldCursor=canvas.style.cursor;
            this.oldTouch=canvas.style.touchAction;
            canvas.style.touchAction='none';
            canvas.style.cursor='grab';
            const on=(name,fn)=>canvas.addEventListener(name,fn,{signal:this.listeners.signal,passive:false});
            const coords=e=>{
                const b=canvas.getBoundingClientRect();
                return [(e.clientX-b.left)*this.w/b.width,(e.clientY-b.top)*this.h/b.height];
            };
            const point = (item,click=false)=>{
                if (!click && item===this.hover) return;
                this.hover=item;
                if (click) this.selected=item===this.selected ? null : item;
                const active=this.hover || this.selected;
                canvas.style.cursor=this.hover?'pointer':'grab';
                this.info(active ? itemDescription(active,this.board) : '');
                this.repaint();
            };
            on('wheel',e=>{
                if (!this.scale) return;
                e.preventDefault();
                const delta=e.deltaY*(e.deltaMode===1 ? 15 : e.deltaMode===2 ? this.h : 1);
                this.zoom(Math.exp(-clamp(delta,-200,200)*.002),...coords(e));
            });
            on('dblclick',()=>{ point(null,true); this.fit(); });
            on('keydown',e=>{
                if (e.metaKey || e.altKey || e.ctrlKey || !this.scale) return;
                const pan=36/this.scale;
                switch (e.key) {
                case 'ArrowLeft': this.cx-=pan; break;
                case 'ArrowRight': this.cx+=pan; break;
                case 'ArrowUp': this.cy+=pan; break;
                case 'ArrowDown': this.cy-=pan; break;
                case '+': case '=': this.zoom(1.25); break;
                case '-': this.zoom(.8); break;
                case '0': this.fit(); break;
                default: return;
                }
                e.preventDefault();
                this.repaint();
            });
            on('pointerdown',e=>{
                if (!this.scale || e.button!==0 || this.drag) return;
                const [x,y]=coords(e);
                this.drag={id:e.pointerId,x,y,cx:this.cx,cy:this.cy};
                canvas.setPointerCapture(e.pointerId);
            });
            on('pointermove',e=>{
                if (!this.scale) return;
                const [x,y]=coords(e), d=this.drag;
                if (!d) return point(this.hit(x,y));
                if (d.id!==e.pointerId || (!d.moved && Math.hypot(x-d.x,y-d.y)<3)) return;
                d.moved=true;
                point(null);
                canvas.style.cursor='grabbing';
                this.cx=d.cx-(x-d.x)/this.scale;
                this.cy=d.cy+(y-d.y)/this.scale;
                this.repaint();
            });
            on('pointerup',e=>{
                const d=this.drag;
                if (d?.id!==e.pointerId) return;
                this.drag=null;
                canvas.style.cursor='grab';
                if (!d.moved) point(this.hit(...coords(e)),true);
            });
            on('lostpointercapture',e=>{
                if (e.pointerId!==this.drag?.id) return;
                this.drag=null;
                canvas.style.cursor='grab';
            });
            on('pointerleave',()=>{if (!this.drag) point(null);});
        }
        draw() {
            const ctx=this.ctx, s=this.scale, {w,h,dpr}=this;
            const colors=document.documentElement.dataset.design==='night' ? themes.dark : themes.light;
            const ox=w/2-this.cx*s, oy=h/2+this.cy*s;
            ctx.setTransform(dpr,0,0,dpr,0,0);
            ctx.clearRect(0,0,w,h);
            const step=10**Math.floor(Math.log10(72/s));
            const bar=step*([5,2,1].find(k=>k*step*s<=72) || 1);
            const grid=bar*s/2;
            ctx.fillStyle=colors.dot;
            for (let x=ox%grid; x<w; x+=grid)
                for (let y=oy%grid; y<h; y+=grid)
                    ctx.fillRect(x-.7,y-.7,1.4,1.4);
            ctx.save();
            ctx.translate(ox,oy); ctx.scale(s,-s);
            ctx.lineCap=ctx.lineJoin='round';
            for (const {path,g} of this.scene.lines) {
                const layer=g.layer;
                ctx.strokeStyle=!this.board ? colors.body :
                    layer===3 ? colors.silk : layer===4 ? colors.backSilk :
                    layer===11 ? colors.edge : (layer===7 || layer===8) ? colors.paste : colors.fab;
                ctx.lineWidth=this.board ? Math.max(.85/s,g.width || 0) : clamp(g.width*s || 1,1.3,3)/s;
                if (g.filled) {
                    ctx.fillStyle=this.board ? ctx.strokeStyle : colors.fill;
                    ctx.fill(path);
                }
                if (!(g.filled && (layer===7 || layer===8))) ctx.stroke(path);
            }
            const active=this.hover || this.selected;
            for (const v of this.scene.items) {
                ctx.save();
                ctx.translate(v.x,v.y);
                ctx.rotate(v.a);
                if (this.board) this.pad(v,colors,active===v);
                else this.pin(v,colors,active===v);
                ctx.restore();
            }
            for (const g of this.scene.texts) {
                if (g.height*s<2) continue;
                ctx.save();
                ctx.translate(...g.points[0]);
                ctx.rotate((g.angle || 0)*RAD);
                const mirror=this.board && [2,4,6,8,10].includes(g.layer);
                ctx.scale((mirror?-1:1)/s,-1/s);
                ctx.font=clamp(g.height*s,9,2048)+'px '+font;
                ctx.fillStyle=colors.ink;
                ctx.textBaseline='middle'; ctx.textAlign='center';
                ctx.fillText(textOf(g.text),0,0);
                ctx.restore();
            }
            ctx.restore();
            if (this.labels) this.annotate(colors,ox,oy,active);
            ctx.fillStyle=colors.muted;
            ctx.fillRect(16,h-15,bar*s,1);
            ctx.fillRect(16,h-19,1,5); ctx.fillRect(16+bar*s,h-19,1,5);
            ctx.textAlign='left'; ctx.textBaseline='middle';
            ctx.font='11px '+font;
            ctx.fillText(mm(bar)+' mm',23+bar*s,h-17);
            ctx.resetTransform();
        }
        pad(v,palette,active) {
            const ctx=this.ctx, s=this.scale, back=v.item.layer===2;
            ctx.fillStyle=back?palette.bottom:palette.top;
            ctx.strokeStyle=back?palette.backRing:palette.ring;
            ctx.lineWidth=.85/s;
            if (v.item.plated!==false) {
                ctx.fill(v.path); ctx.stroke(v.path);
            }
            if (v.drill) {
                ctx.fillStyle=palette.hole;
                ctx.fill(v.drill);
                ctx.stroke(v.drill);
            }
            if (active) {
                ctx.lineWidth=2.5/s;
                ctx.strokeStyle=palette.focus;
                ctx.stroke(v.path);
            }
        }
        pin(v,palette,active) {
            const ctx=this.ctx, s=this.scale;
            const width=clamp(.18*s,1.2,2.5);
            const r=clamp(.14*s,1.8,4.5)/s;
            const bubble=Math.min(v.len/3,clamp(.35*s,2,7)/s);
            ctx.strokeStyle=active?palette.focus:palette.pin;
            ctx.lineWidth=(active?width+2:width)/s;
            if (v.item.hidden) {ctx.globalAlpha=.45; ctx.setLineDash([3/s,3/s]);}
            ctx.beginPath(); ctx.moveTo(0,0);
            ctx.lineTo(v.item.inverted ? v.len-2*bubble : v.len,0);
            ctx.stroke();
            if (v.item.inverted && bubble) {
                ctx.beginPath(); ctx.arc(v.len-bubble,0,bubble,0,TAU); ctx.stroke();
            }
            if (v.item.clock) {
                ctx.beginPath();
                ctx.moveTo(v.len,bubble);
                ctx.lineTo(v.len+1.55*bubble,0);
                ctx.lineTo(v.len,-bubble);
                ctx.stroke();
            }
            ctx.beginPath(); ctx.arc(0,0,r,0,TAU);
            ctx.fillStyle=palette.paper;
            ctx.fill(); ctx.stroke();
        }
        annotate(colors,ox,oy,active) {
            const s=this.scale;
            const labels=new Labels(this.ctx,this.w,this.h);
            const itemLabel=(v,name)=>{
                const x=ox+s*v.x,y=oy-s*v.y;
                if (this.board) {
                    if (!v.item.number || v.item.plated===false) return;
                    const label=textOf(v.item.number);
                    const w=(v.drill ? v.dx : v.w)*s, h=(v.drill ? v.dy : v.h)*s;
                    const size=Math.min(16,w/(.6*label.length+.25),h*.87);
                    const ink=v.drill ? colors.ink : v.item.layer===2 ? '#102f51' : colors.padText;
                    labels.draw(label,x,y,size,ink);
                    return;
                }
                const len=v.len*s, reverse=v.c < -1e-6 || (Math.abs(v.c)<1e-6 && v.s<0);
                const angle=-v.a+(reverse?Math.PI:0);
                const pitch=v.pitch*s;
                if (pitch<8.85 && v!==active) return;
                const size=clamp(Math.min(2.3*s,pitch-.85),8,15);
                if (name) {
                    const gap=(v.item.clock ? 1.1:.5)*size;
                    if (v.item.name===v.item.number || v.item.hidden) return;
                    if (this.scene.discrete && len>=size*1.8) {
                        // 三极管、发光二极管等的图形直接连到引脚。管脚名沿引线排布。
                        labels.draw(textOf(v.item.name),x+v.c*len*.5+Math.sin(angle)*size,
                            y-v.s*len*.5-Math.cos(angle)*size,size,colors.label,angle);
                        return;
                    }
                    labels.draw(textOf(v.item.name),x+v.c*(len+gap),y-v.s*(len+gap),
                        size,active===v ? colors.focus : colors.label,angle,reverse?'right':'left');
                } else {
                    // 数字放在连接点外，短引脚也不遮住端点和相邻引脚。
                    const gap=clamp(.33*s,5,10);
                    labels.draw(textOf(v.item.number),x-v.c*gap,y+v.s*gap,
                        clamp(size*.9,8,13),colors.pin,angle,reverse?'left':'right');
                }
            };
            if (active) itemLabel(active,false);
            for (const item of this.scene.items) if (item!==active) itemLabel(item,false);
            if (!this.board) {
                if (active) itemLabel(active,true);
                for (const item of this.scene.items) if (item!==active) itemLabel(item,true);
            }
        }
    };
})();
