// 文本工具与命令行使用同一套转换规则。输入、输出和匹配内容只在本窗口中处理。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const read = id => $(id).value;
    const assert = (ok, text) => { if (!ok) throw new Error(text); };
    const utf8 = new TextEncoder();
    const text = bytes => {
        try { return new TextDecoder('utf-8',{fatal:true,ignoreBOM:true}).decode(bytes); }
        catch { throw new Error('结果不是有效的 UTF-8 文本，请切换到 HEX 字节'); }
    };
    function encodeBytes(bytes) {
        let str = '';
        for (let i=0; i<bytes.length; i+=8192)
            str += String.fromCharCode(...bytes.subarray(i,i+8192));
        return btoa(str);
    }
    function codec({input='',mode='base64',actionMode='encode',format='text'}) {
        assert(typeof input === 'string' && input.length <= 131072, '输入上限为 131072 个字符');
        assert(['base64','base64url','url','form'].includes(mode) &&
            ['encode','decode'].includes(actionMode) && ['hex','text'].includes(format),'请选择正确的编解码选项');
        const hex = format === 'hex', url = mode === 'url' || mode === 'form';
        let output, bytes;
        if (actionMode === 'encode') {
            if (hex) {
                const cleaned = input.replace(/\s/g,'');
                assert(/^[0-9a-f]*$/i.test(cleaned) && cleaned.length%2===0,'HEX 请按两个十六进制数字组成一个字节');
                bytes = Uint8Array.from(cleaned.match(/../g)||[], pair=>parseInt(pair,16));
            } else bytes = utf8.encode(input);
            if (url) {
                output = '';
                for (const b of bytes) {
                    const c = String.fromCharCode(b);
                    output += (mode === 'form' ? /[a-zA-Z0-9_.*-]/ : /[a-zA-Z0-9_.~-]/).test(c)
                        ? c : mode === 'form' && b === 32 ? '+' : '%'+b.toString(16).padStart(2,'0').toUpperCase();
                }
            } else {
                output = encodeBytes(bytes);
                if (mode==='base64url') output = output.replaceAll('+','-').replaceAll('/','_').replace(/=+$/,'');
            }
        } else {
            if (url) {
                const arr = [], raw = utf8.encode(mode==='form' ? input.replaceAll('+',' ') : input);
                for (let i=0;i<raw.length;i++) {
                    if (raw[i] !== 37) { arr.push(raw[i]); continue; }
                    const pair = String.fromCharCode(raw[++i],raw[++i]);
                    assert(/^[a-f0-9]{2}$/i.test(pair),'百分号后需要两个十六进制数字');
                    arr.push(parseInt(pair,16));
                }
                bytes = Uint8Array.from(arr);
            } else {
                let str = input.replace(/\s/g,'');
                if (mode === 'base64url') {
                    assert(!/[+/]/.test(str),'Base64URL 不能使用 + 或 /');
                    str = str.replaceAll('-','+').replaceAll('_','/');
                }
                try { bytes = Uint8Array.from(atob(str), c=>c.charCodeAt(0)); }
                catch { throw new Error('Base64 字符或填充长度不正确'); }
                assert(encodeBytes(bytes).replace(/=+$/,'')===str.replace(/=+$/,''),'Base64 尾部无效');
            }
            output = hex ? Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join(' ').toUpperCase() : text(bytes);
        }
        return {output,bytes:bytes.length};
    }

    const units = {s:1000000000n,ms:1000000n,us:1000n,ns:1n};
    const pad = (v,n=2)=>String(v).padStart(n,'0');
    const floorDiv = (v,n)=>v<0n ? (v-n+1n)/n : v/n;
    function timestamp({input='',unit='auto',zone='local',from='unix'}) {
        const raw = String(input).trim();
        assert(['local','utc','beijing'].includes(zone) && (unit==='auto' || Object.hasOwn(units,unit)), '时区或单位无效');
        let nanos;
        if (from === 'now') nanos = BigInt(Date.now()) * units.ms;
        else if (from === 'date') {
            const match = /^(\d{4})-(\d\d)-(\d\d)[T ](\d\d):(\d\d)(?::(\d\d)(?:\.(\d{1,9}))?)?$/.exec(raw);
            assert(match,'请输入完整日期和时间，可附加最多 9 位小数');
            const [,year,month,day,hour,minute,second='00',fraction=''] = match;
            const wall = year+'-'+month+'-'+day+'T'+hour+':'+minute+':'+second;
            const date = new Date(wall + (zone==='utc' ? 'Z' : zone==='beijing' ? '+08:00' : ''));
            assert(Number.isFinite(date.getTime()), '日期或时间无效');
            nanos = BigInt(date.getTime()) * units.ms + BigInt(fraction.padEnd(9,'0'));
            assert(formatDate(nanos, zone).slice(0,19)===wall.replace('T',' '),'日期不存在，请检查日历或夏令时');
        } else {
            assert(from==='unix' && /^-?\d{1,24}(?:\.\d{1,9})?$/.test(raw),'请输入有效的 Unix 时间戳');
            const [digits,frac=''] = raw.replace(/^-/,'').split('.');
            if (unit==='auto') unit = digits.length<=10 ? 's' : digits.length<=13 ? 'ms' : digits.length<=16 ? 'us' : 'ns';
            const precision = String(units[unit]).length-1;
            assert(frac.length<=precision,'精度超过纳秒');
            nanos = (BigInt(digits)*units[unit] + BigInt(frac.padEnd(precision,'0'))) * (raw[0]==='-'?-1n:1n);
        }
        const result = {unit, date:formatDate(nanos,zone),utc:formatDate(nanos,'utc'),local:formatDate(nanos,'local'),beijing:formatDate(nanos,'beijing')};
        for (const [name,mul] of Object.entries(units)) result[name] = String(floorDiv(nanos,mul));
        return result;
    }
    function formatDate(nanos,zone) {
        const seconds = floorDiv(nanos,units.s);
        let ms = Number(seconds)*1000;
        if (zone==='local') ms -= new Date(ms).getTimezoneOffset()*60000;
        if (zone==='beijing') ms += 28800000;
        const d = new Date(ms);
        assert(Number.isFinite(ms) && d.getUTCFullYear()>=0 && d.getUTCFullYear()<=9999,'日期超出 0000 至 9999 年范围');
        return d.toISOString().slice(0,19).replace('T',' ') + '.' + pad(nanos-seconds*units.s,9);
    }

    // 在隔离线程内编译及匹配。只传入数据，不将表达式当作脚本执行。
    function regexJob({data}) {
        try {
            const {input='',pattern='',flags='g',replacement=''} = data;
            if (!pattern || pattern.length>2048 || input.length>65536 || replacement.length>256 ||
                ![input,pattern,flags,replacement].every(x=>typeof x==='string') || !/^[gimsuy]{0,6}$/.test(flags))
                throw new Error('请检查表达式、标志或输入长度');
            const re = new RegExp(pattern,flags);
            const matches = [];
            let item, budget=0;
            while ((item=re.exec(input))) {
                if (matches.length>=1000) throw new Error('超过 1000 处匹配，请缩小文本范围');
                budget += item.length * 8;
                for (const capture of item) budget += capture?.length || 0;
                if (budget>160000) throw new Error('捕获内容过长，请缩小范围');
                matches.push({index:item.index,value:item[0],groups:item.slice(1),named:item.groups||{}});
                if (!re.global) break;
                if (!item[0].length) re.lastIndex += re.unicode && input.codePointAt(re.lastIndex)>65535 ? 2 : 1;
            }
            if (matches.length * replacement.length * (replacement.includes('$') ? input.length+1 : 1) > 4000000) {
                // Avoid allocating a huge repeated expansion from $' or nested captures.
                const refs = replacement.match(/\$[\x60']|\$<[^>]*>|\$\d\d?|\$&/g)||[];
                if (refs.length) {
                    let bound=0;
                    for (const match of matches) for (const ref of refs) {
                        bound += ref==="$'" || ref==='$\x60' ? input.length : ref==='$&' ? match.value.length :
                            ref[1]==='<' ? match.named[ref.slice(2,-1)]?.length||0 :
                            Math.max(match.groups[Number(ref.slice(1))-1]?.length||0,match.groups[Number(ref[1])-1]?.length||0);
                        if (bound>262144) throw new Error('替换结果过长');
                    }
                }
            }
            re.lastIndex=0;
            const output = input.replace(re,replacement);
            if (output.length>262144) throw new Error('替换结果过长');
            postMessage({matches,output,count:matches.length});
        } catch (err) { postMessage({error:err.message}); }
    }
    function regex(params) {
        return new Promise((resolve,reject)=>{
            const src=URL.createObjectURL(new Blob(['onmessage='+regexJob.toString()],{type:'text/javascript'}));
            let worker;
            try { worker=new Worker(src); } finally { URL.revokeObjectURL(src); }
            const finish = data=>{
                worker.terminate();
                clearTimeout(timer);
                if (data.error) reject(new Error(data.error)); else resolve(data);
            };
            const timer=setTimeout(()=>finish({error:'匹配超过 600 ms，已终止。请简化表达式'}),600);
            worker.onmessage=e=>finish(e.data);
            worker.onerror=()=>finish({error:'正则线程启动失败'});
            worker.postMessage(params);
        });
    }

    const bar = (name,icon,actions='')=>'<header class="bar"><h2><i data-icon="'+icon+'"></i>'+name+'</h2><span style="flex:1"></span>'+actions+'</header>';
    const warn = (id,msg='')=>{ $(id).textContent=msg; $(id).hidden=!msg; };
    function panel(id,html) {
        $(id).innerHTML='<section class="panel lab-panel">'+html+'</section>';
        $(id).querySelectorAll('[data-icon]').forEach(el=>setIcon(el,el.dataset.icon));
    }
    class CodecPage {
        constructor(copy) {
            panel('codec',bar('编码解码','codec',`
                <select id="cxMode" aria-label="编码方式"><option value="base64">Base64</option><option value="base64url">Base64URL</option>
                <option value="url">URL 组件</option><option value="form">URL 表单</option></select>
                <select id="cxFormat" aria-label="原始格式"><option value="text">UTF-8 文本</option><option value="hex">HEX 字节</option></select>`)+`
                <div class="lab-dual">
                  <div class="lab-sheet"><div class="lab-row"><label for="cxInput">输入</label><small id="cxCount"></small><button id="cxClear" class="quiet">清空</button></div>
                    <textarea id="cxInput" spellcheck="false" maxlength="131072" placeholder="在此输入或粘贴内容"></textarea>
                    <div class="lab-row"><button class="primary" id="cxEncode">编码</button><button id="cxDecode">解码</button>
                    <button id="cxSwap" title="将结果放回输入区并反向转换"><i data-icon="relay"></i>互换</button></div></div>
                  <div class="lab-sheet"><div class="lab-row"><label for="cxOutput">结果</label><small id="cxSize"></small>
                    <button id="cxCopy" class="quiet"><i data-icon="copy"></i>复制</button></div>
                    <textarea id="cxOutput" spellcheck="false" readonly placeholder="结果将显示在这里"></textarea>
                    <div class="lab-row"><span id="cxInfo" class="lab-note"></span><span class="lab-error" id="cxError" role="alert" hidden></span></div>
                  </div>
                </div>`);
            this.dir='encode';
            $('cxEncode').onclick=()=>this.update('encode');
            $('cxDecode').onclick=()=>this.update('decode');
            $('cxCopy').onclick=()=>copy(read('cxOutput'));
            $('cxSwap').onclick=()=>{
                $('cxInput').value=read('cxOutput');
                this.update(this.dir==='encode'?'decode':'encode');
            };
            $('cxClear').onclick=()=>{ $('cxInput').value=''; this.update(); $('cxInput').focus(); };
            $('cxMode').onchange=$('cxFormat').onchange=$('cxInput').oninput=()=>this.update();
            this.update();
        }
        settings() { return {mode:read('cxMode'),format:read('cxFormat'),actionMode:this.dir,inputLength:read('cxInput').length}; }
        update(dir=this.dir) {
            this.dir=dir;
            const input=read('cxInput');
            $('cxEncode').classList.toggle('primary',dir==='encode');
            $('cxDecode').classList.toggle('primary',dir==='decode');
            $('cxCount').textContent=input.length+' 字符';
            let output='', error='', bytes=0;
            try { ({output,bytes}=codec({...this.settings(),input})); }
            catch(e) { error=e.message; }
            $('cxOutput').value=output;
            $('cxSize').textContent=output.length+' 字符';
            $('cxCopy').disabled=!output;
            $('cxSwap').disabled=!output || output.length>131072;
            $('cxInfo').textContent=error ? '' : (dir==='encode'?'原始':'解码后')+'数据 · '+bytes+' B';
            warn('cxError',error);
        }
    }

    class TimePage {
        constructor(copy) {
            const labels={s:'秒',ms:'毫秒',us:'微秒',ns:'纳秒',local:'本地时间',utc:'UTC',beijing:'北京时间'};
            panel('timestamp',bar('时间戳转换','clock','<span class="lab-note" id="tsNow"></span><button id="tsFill">使用当前时间</button>')+`
              <div class="lab-time">
                <div class="lab-sheet">
                  <label for="tsInput">Unix 时间戳</label>
                  <div class="lab-row"><input id="tsInput" placeholder="输入整数或小数" maxlength="36" spellcheck="false">
                    <select id="tsUnit" aria-label="时间戳单位"><option value="auto">自动识别</option><option value="s">秒</option>
                       <option value="ms">毫秒</option><option value="us">微秒</option><option value="ns">纳秒</option></select></div>
                  <button id="tsConvert" class="primary">转为日期时间</button>
                  <label for="tsDate">日期时间</label>
                  <div class="lab-row"><input id="tsDate" placeholder="YYYY-MM-DD HH:mm:ss" maxlength="29" spellcheck="false">
                    <select id="tsZone" aria-label="时区"><option value="local">本地时间</option><option value="utc">UTC</option><option value="beijing">北京时间</option></select></div>
                  <button id="tsReverse">转为时间戳</button>
                  <span class="lab-note">支持秒以下 1–9 位小数。早期日期请手动选定单位。</span>
                  <span class="lab-error" role="alert" id="tsError" hidden></span>
                </div>
                <div class="lab-sheet lab-times">`+Object.entries(labels).map(([key,label])=>`
                   <div class="lab-row"><span>${label}</span><output id="ts-${key}">—</output>
                   <button class="icon" data-copy="${key}" title="复制${label}" aria-label="复制${label}" disabled><i data-icon="copy"></i></button></div>`).join('')+'</div></div>');
            this.from='unix';
            $('tsFill').onclick=()=>{ $('tsInput').value=String(Date.now()); $('tsUnit').value='ms'; this.update('unix'); };
            $('tsConvert').onclick=()=>this.update('unix');
            $('tsReverse').onclick=()=>this.update('date');
            $('tsInput').onkeydown=e=>{if(e.key==='Enter')this.update('unix');};
            $('tsDate').onkeydown=e=>{if(e.key==='Enter')this.update('date');};
            $('tsInput').oninput=()=>this.invalidate('unix');
            $('tsDate').oninput=()=>this.invalidate('date');
            $('tsUnit').onchange=$('tsZone').onchange=()=>{ if(this.last)this.update(this.from); };
            this.buttons=$('timestamp').querySelectorAll('[data-copy]');
            this.buttons.forEach(b=>b.onclick=()=>copy(this.last[b.dataset.copy]));
        }
        settings() {return {unit:read('tsUnit'),zone:read('tsZone'),from:this.from};}
        enter() {
            this.leave();
            const tick=()=>{ $('tsNow').textContent='当前时间戳  '+Math.floor(Date.now()/1000)+' s'; };
            tick(); this.interval=setInterval(tick,1000);
        }
        leave() { clearInterval(this.interval); }
        invalidate(from) {
            this.from=from;
            this.last=null;
            this.buttons.forEach(b=>{ b.disabled=true; $('ts-'+b.dataset.copy).textContent='—'; });
            $(from==='unix'?'tsDate':'tsInput').value='';
            warn('tsError');
        }
        update(from) {
            this.invalidate(from);
            try {
                const r=timestamp({...this.settings(),input:read(from==='unix'?'tsInput':'tsDate')});
                if(from==='unix') $('tsDate').value=r.date;
                else {
                    if (r.unit==='auto') $('tsUnit').value='ms';
                    $('tsInput').value=r[read('tsUnit')];
                }
                this.last=r;
                this.buttons.forEach(b=>{ b.disabled=false; $('ts-'+b.dataset.copy).textContent=r[b.dataset.copy]; });
            } catch(e) { warn('tsError',e.message); }
        }
    }

    class RegexPage {
        constructor(copy) {
            panel('regex',bar('正则表达式调试','regex','<span class="lab-note">ECMAScript</span><button id="rxClear" class="quiet">清空</button>')+`
              <div class="lab-row lab-pattern"><input id="rxPattern" aria-label="表达式" placeholder="输入正则表达式，无需两侧斜杠" maxlength="2048" spellcheck="false">
              <div class="lab-flags">`+['g 全局','i 忽略大小写','m 多行','s 点匹配换行','u Unicode','y 粘连'].map(v=>`<button title="${v}" aria-label="${v}" aria-pressed="${v[0]==='g'}">${v[0]}</button>`).join('')+`</div>
              <button id="rxRun" class="primary">匹配</button></div>
              <div class="lab-dual"><div class="lab-sheet">
                <label for="rxInput">测试文本</label>
                <textarea id="rxInput" placeholder="输入待匹配的日志或报文" maxlength="65536" spellcheck="false"></textarea>
                <input id="rxReplace" aria-label="替换模板" maxlength="256" placeholder="替换模板 · 支持 $1 和 $&，留空删除匹配" spellcheck="false">
              </div><div class="lab-sheet">
                <div class="lab-row"><select aria-label="查看结果" id="rxView"><option value="matches">匹配与分组</option><option value="highlight">高亮预览</option><option value="output">替换结果</option></select>
                <small id="rxCount"></small><button class="quiet" id="rxCopy"><i data-icon="copy"></i>复制</button></div>
                <pre id="rxResult" tabindex="0"></pre><span class="lab-error" id="rxError" role="alert" hidden></span>
              </div></div>`);
            this.flags=$('regex').querySelectorAll('.lab-flags button');
            for (const b of this.flags) b.onclick=()=>{
                b.setAttribute('aria-pressed',b.getAttribute('aria-pressed')!=='true'); this.schedule();
            };
            this.generation=0;
            for (const id of ['rxInput','rxPattern','rxReplace']) $(id).oninput=()=>this.schedule();
            $('rxView').onchange=()=>this.draw();
            $('rxRun').onclick=()=>this.schedule(0);
            $('rxCopy').onclick=()=>copy($('rxResult').textContent);
            $('rxClear').onclick=()=>{
                for(const id of ['rxInput','rxPattern','rxReplace']) $(id).value='';
                this.schedule();
            };
            this.draw();
        }
        settings() {
            return {flags:[...this.flags].filter(b=>b.getAttribute('aria-pressed')==='true').map(b=>b.textContent).join(''),
                inputLength:read('rxInput').length,patternLength:read('rxPattern').length,view:read('rxView')};
        }
        schedule(delay=260) {
            const gen=++this.generation;
            clearTimeout(this.timer); this.result=null; this.draw(); warn('rxError');
            if (!read('rxPattern')) return;
            this.timer=setTimeout(async()=>{
                try {
                    const result=await regex({...this.settings(),pattern:read('rxPattern'),input:read('rxInput'),replacement:read('rxReplace')});
                    if(gen===this.generation){this.result=result; this.draw();}
                } catch(e) { if(gen===this.generation)warn('rxError',e.message); }
            },delay);
        }
        draw() {
            const el=$('rxResult'), result=this.result;
            el.textContent='';
            $('rxCount').textContent=result ? result.count+' 处匹配' : '';
            $('rxCopy').disabled=!result;
            if(!result) return;
            if(read('rxView')==='output') el.textContent=result.output;
            else if(read('rxView')==='matches') el.textContent=result.matches.map((m,i)=>
                (i+1)+'  ['+m.index+', '+(m.index+m.value.length)+')  '+JSON.stringify(m.value)+
                (m.groups.length?'\n    分组  '+JSON.stringify(m.groups):'')+
                (Object.keys(m.named).length?'\n    命名  '+JSON.stringify(m.named):'')).join('\n\n');
            else {
                let pos=0;
                const raw=read('rxInput');
                for (const m of result.matches) {
                    const mark=document.createElement('mark');
                    mark.textContent=m.value||'│';
                    el.append(raw.slice(pos,m.index),mark);
                    pos=m.index+m.value.length;
                }
                el.append(raw.slice(pos));
            }
            $('rxCopy').disabled=!el.textContent;
        }
    }

    const runners={codec,timestamp,regex};
    window.ToolLabs=class {
        constructor(post,toast) {
            this.post=post;
            const copy=value=>{
                if (value.length>240000) return toast('内容过长，请在结果区分段复制',true);
                const field=document.createElement('textarea');
                field.style.cssText='position:fixed;left:-10000px'; field.value=value;
                const active=document.activeElement;
                document.body.append(field);
                field.select();
                let ok=false;
                try { ok=document.execCommand('copy'); } finally {field.remove();active?.focus();}
                toast(ok?'已复制到剪贴板':'请选中文字后手动复制',!ok);
            };
            this.pages={ota:new OtaPage(post,toast),bandwidth:new BandwidthPage(post,toast),
                netdiag:new NetdiagPage(post,toast),relay:new RelayPage(post,toast),
                codec:new CodecPage(copy),timestamp:new TimePage(copy),regex:new RegexPage(copy)};
            this.show('');
        }
        has(view) {return Object.hasOwn(this.pages,view);}
        show(view) {
            if(this.active && this.active!==view)this.pages[this.active].leave?.();
            this.active=this.has(view)?view:'';
            $('panels').classList.toggle('in-lab',!!this.active);
            for(const key of Object.keys(this.pages)) $(key).hidden=key!==view;
            if(this.active)this.pages[view].enter?.();
        }
        settings() {return Object.fromEntries(Object.entries(this.pages).map(([id,page])=>[id,page.settings()]));}
        receive(msg) {
            if(msg.type==='cliLab') {this.run(msg); return true;}
            if(!this.has(msg.type))return false;
            this.pages[msg.type].receive?.(msg);
            return true;
        }
        async run({id,tool,params}) {
            try {
                assert(Object.hasOwn(runners,tool),'未知工具');
                const data=await runners[tool](params);
                assert(JSON.stringify(data).length<450000,'结果过长，请分段处理');
                this.post('cliResult',{id,result:{ok:true,...data}});
            } catch(e) {this.post('cliResult',{id,error:e.message});}
        }
    };
})();
