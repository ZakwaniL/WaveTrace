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
        // JSON 数字到达 WebView 时可能已舍入。不能再用 BigInt 还原丢失的低位。
        assert(from==='now' || typeof input==='string' || Number.isSafeInteger(input),
            '小数或超出安全整数范围的时间戳请用字符串传入，以保留纳秒精度');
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

    // 日历只做公历运算，避免系统时区和夏令时影响月长或星期。确认时再按所选时区换算。
    function monthStart(year,month) {
        const d=new Date(0);
        d.setUTCFullYear(year,month-1,1);
        return d;
    }
    function daysInMonth(year,month) {
        const end=monthStart(year,month+1);
        end.setUTCDate(0);
        return end.getUTCDate();
    }
    const dateFields=['tsYear','tsMonth','tsDay'];
    const timeFields=['tsHour','tsMinute','tsSecond'];
    const clockParts=['pickHour','pickMinute','pickSecond'];
    const segments=[...dateFields,...timeFields,'tsFraction'];
    function timestampPicker() {
        const column=(id,label,count)=>`<label>${label}<select id="${id}" size="7" aria-label="${label}">`+
            Array.from({length:count},(_,i)=>'<option>'+pad(i)+'</option>').join('')+'</select></label>';
        return `<dialog id="tsPicker" aria-labelledby="tsTitle">
            <div class="bar"><h2 id="tsTitle"><i data-icon="calendar"></i>选择日期和时间</h2>
                <span id="pickZone" class="tag"></span><span class="spacer"></span>
                <button class="icon close" aria-label="取消选择"><i data-icon="close"></i></button></div>
            <div class="ts-pick-body">
                <div class="ts-calendar">
                    <div class="ts-month">
                        <button class="icon" id="pickPrev" aria-label="上个月"><i data-icon="right"></i></button>
                        <input id="pickYear" type="number" min="0" max="9999" aria-label="日历年份"> 年
                        <select id="pickMonth" aria-label="日历月份">`+
                            Array.from({length:12},(_,i)=>'<option value="'+(i+1)+'">'+(i+1)+' 月</option>').join('')+`</select>
                        <button class="icon" id="pickNext" aria-label="下个月"><i data-icon="right"></i></button>
                    </div>
                    <div class="ts-week" aria-hidden="true">`+[...'一二三四五六日'].map(day=>'<span>'+day+'</span>').join('')+`</div>
                    <div id="pickDays" role="group" aria-label="选择日期"></div>
                </div>
                <div class="ts-clock">${column('pickHour','时',24)}${column('pickMinute','分',60)}${column('pickSecond','秒',60)}</div>
            </div>
            <div class="ts-pick-actions">
                <button id="pickToday">今天</button><button id="pickZero">零点</button>
                <output id="pickPreview" aria-label="已选时间"></output>
                <button id="pickCancel">取消</button><button class="primary" id="pickApply">确定</button>
            </div>
        </dialog>`;
    }
    class DateTimePicker {
        constructor(apply) {
            this.dialog=$('tsPicker');
            $('pickPrev').onclick=()=>this.shift(-1);
            $('pickNext').onclick=()=>this.shift(1);
            $('pickMonth').onchange=()=>this.setDate(this.year,+read('pickMonth'),this.preferredDay);
            $('pickYear').onfocus=()=>$('pickYear').select();
            $('pickYear').oninput=()=>{
                const y=read('pickYear');
                const valid=/^\d{1,4}$/.test(y);
                $('pickApply').disabled=!valid;
                if (valid) this.setDate(+y,this.month,this.day,true);
                else this.preview();
            };
            for (const id of clockParts) $(id).onchange=()=>this.preview();
            $('pickToday').onclick=()=>this.setDate(...this.today());
            $('pickZero').onclick=()=>{
                this.fraction='';
                this.setTime(['00','00','00']);
            };
            this.dialog.querySelector('.close').onclick=$('pickCancel').onclick=()=>this.dialog.close();
            $('pickApply').onclick=()=>{
                const fields=[pad(this.year,4),pad(this.month),pad(this.day),...clockParts.map(read),this.fraction];
                this.dialog.close();
                apply(fields);
            };
            this.dialog.onkeydown=e=>{
                if (e.key==='Enter' && !e.isComposing && !e.repeat && !e.target.closest('button, #pickMonth')) {
                    e.preventDefault();
                    $('pickApply').click();
                }
            };
            $('pickDays').onkeydown=e=>{
                const delta={ArrowUp:-7,ArrowDown:7,ArrowLeft:-1,ArrowRight:1}[e.key];
                if (!delta) return;
                e.preventDefault();
                const d=monthStart(this.year,this.month);
                d.setUTCDate(this.day+delta);
                if (d.getUTCFullYear()>=0 && d.getUTCFullYear()<=9999) {
                    this.setDate(d.getUTCFullYear(),d.getUTCMonth()+1,d.getUTCDate());
                    $('pickDays').querySelector('[aria-pressed=true]').focus();
                }
            };
        }
        preview() {
            $('pickPreview').textContent=$('pickApply').disabled ? '年份范围为 0000–9999' :
                pad(this.year,4)+'-'+pad(this.month)+'-'+pad(this.day)+' '+clockParts.map(read).join(':')+
                (this.fraction ? '.'+this.fraction : '');
        }
        today() {
            return formatDate(BigInt(Date.now())*units.ms,read('tsZone')).slice(0,10).split('-').map(Number);
        }
        show(clock) {
            const [y,m,d]=this.today();
            const month=+read('tsMonth');
            this.setDate(read('tsYear').length===4 ? +read('tsYear') : y,
                         month>=1 && month<=12 ? month : m,+read('tsDay') || d);
            this.fraction=read('tsFraction');
            $('pickZone').textContent=$('tsZone').selectedOptions[0].textContent;
            this.dialog.showModal();
            this.setTime(timeFields.map(read));
            (clock ? $('pickHour') : $('pickDays').querySelector('[aria-pressed=true]')).focus();
        }
        setTime(values) {
            clockParts.forEach((id,i)=>{
                const select=$(id), value=+values[i];
                select.selectedIndex=value>=0 && value<select.length ? value : 0;
                const row=select.selectedOptions[0].getBoundingClientRect().height;
                select.scrollTop=Math.round((select.selectedIndex-3)*row);
            });
            this.preview();
        }
        shift(delta) {
            const d=monthStart(this.year,this.month+delta);
            this.setDate(d.getUTCFullYear(),d.getUTCMonth()+1,this.preferredDay);
        }
        setDate(y,m,d,editing=false) {
            if (y<0 || y>9999) return;
            const count=daysInMonth(y,m);
            this.year=y;
            this.month=m;
            if (!editing) this.preferredDay=d;
            this.day=Math.min(count,Math.max(1,this.preferredDay));
            if (!editing) $('pickYear').value=y;
            $('pickMonth').value=m;
            $('pickPrev').disabled=y===0 && m===1;
            $('pickNext').disabled=y===9999 && m===12;
            $('pickApply').disabled=false;
            this.preview();
            const start=(monthStart(y,m).getUTCDay()+6)%7;
            const [ty,tm,td]=this.today();
            const days=$('pickDays');
            days.replaceChildren();
            for(let i=1;i<=count;i++) {
                const button=document.createElement('button');
                button.textContent=i;
                if (i===1) button.style.gridColumnStart=start+1;
                button.setAttribute('aria-label',y+'年'+m+'月'+i+'日');
                if (y===ty && m===tm && td===i) button.setAttribute('aria-current','date');
                button.setAttribute('aria-pressed',String(i===this.day));
                button.tabIndex=i===this.day ? 0 : -1;
                button.onclick=()=>{
                    const old=days.querySelector('[aria-pressed=true]');
                    old.setAttribute('aria-pressed','false');
                    old.tabIndex=-1;
                    this.day=this.preferredDay=i;
                    this.preview();
                    button.setAttribute('aria-pressed','true');
                    button.tabIndex=0;
                };
                days.append(button);
            }
        }
    }

    function preciseUnix(ns,unit) {
        const n=BigInt(ns), scale=units[unit], value=n<0n ? -n : n;
        const fraction=pad(value%scale,String(scale).length-1).replace(/0+$/,'');
        return (n<0n ? '-' : '')+String(value/scale)+(fraction ? '.'+fraction : '');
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
                  <div id="tsParts">
                    <div class="ts-labels"><label for="tsYear">日期</label><label for="tsZone">时区</label></div>
                    <div class="ts-row">
                      <div class="ts-box" id="tsDate" role="group" aria-label="日期">
                        <input id="tsYear" aria-label="年" inputmode="numeric" maxlength="4" placeholder="YYYY"><span>年</span>
                        <input id="tsMonth" aria-label="月" inputmode="numeric" maxlength="2" placeholder="MM"><span>月</span>
                        <input id="tsDay" aria-label="日" inputmode="numeric" maxlength="2" placeholder="DD"><span>日</span>
                        <button class="icon" id="tsCalendar" aria-label="选择日期" title="选择日期和时间" aria-haspopup="dialog" aria-controls="tsPicker"><i data-icon="calendar"></i></button>
                      </div>
                      <select id="tsZone" aria-label="时区"><option value="local">本地时间</option><option value="utc">UTC</option><option value="beijing">北京时间</option></select>
                    </div>
                    <div class="ts-labels"><label for="tsHour">时间 <small>24 小时制</small></label><label for="tsFraction">小数秒 <small>可选</small></label></div>
                    <div class="ts-row">
                      <div class="ts-box" id="tsTime" role="group" aria-label="时间">
                        <input id="tsHour" aria-label="时" inputmode="numeric" maxlength="2" placeholder="时"><span>:</span>
                        <input id="tsMinute" aria-label="分" inputmode="numeric" maxlength="2" placeholder="分"><span>:</span>
                        <input id="tsSecond" aria-label="秒" inputmode="numeric" maxlength="2" placeholder="秒">
                        <button class="icon" id="tsClock" aria-label="选择时间" title="选择时、分、秒" aria-haspopup="dialog" aria-controls="tsPicker"><i data-icon="clock"></i></button>
                      </div>
                      <div class="ts-box ts-sub"><span>.</span><input id="tsFraction" inputmode="numeric" maxlength="9" placeholder="1–9 位" autocomplete="off"></div>
                    </div>
                  </div>
                  <button id="tsReverse">转为时间戳</button>
                  <span class="lab-note">可连续输入数字，或粘贴完整日期时间。时间留空按零点计算。</span>
                  ${timestampPicker()}
                  <span class="lab-error" role="alert" id="tsError" hidden></span>
                </div>
                <div class="lab-sheet lab-times">`+Object.entries(labels).map(([key,label])=>`
                   <div class="lab-row"><span>${label}</span><output id="ts-${key}">—</output>
                   <button class="icon" data-copy="${key}" title="复制${label}" aria-label="复制${label}" disabled><i data-icon="copy"></i></button></div>`).join('')+'</div></div>');
            this.from='unix';
            $('tsFill').onclick=()=>{ $('tsInput').value=String(Date.now()); $('tsUnit').value='ms'; this.update('unix'); };
            $('tsConvert').onclick=()=>this.update('unix');
            $('tsReverse').onclick=()=>this.update('date');
            this.picker=new DateTimePicker(fields=>{
                this.fill(fields);
                this.update('date');
            });
            $('tsCalendar').onclick=()=>this.picker.show(false);
            $('tsClock').onclick=()=>this.picker.show(true);
            $('tsInput').onkeydown=e=>{if(e.key==='Enter' && !e.isComposing)this.update('unix');};
            $('tsInput').oninput=()=>this.invalidate('unix');
            $('tsParts').onpaste=e=>this.paste(e);
            segments.forEach((id,i)=>{
                const field=$(id), previous=$(segments[i-1]), next=$(segments[i+1]);
                field.onfocus=()=>field.select();
                field.onblur=()=>{
                    if (field.maxLength===2 && field.value.length===1) field.value=pad(field.value);
                };
                field.oninput=e=>{
                    if (e.isComposing) return;
                    field.value=field.value.normalize('NFKC').replace(/\D/g,'');
                    this.invalidate('date');
                    if (next && field.value.length===field.maxLength && e.inputType==='insertText') next.focus();
                };
                field.onkeydown=e=>{
                    if (e.isComposing || e.ctrlKey || e.metaKey || e.altKey) return;
                    if (e.key==='Enter') {
                        e.preventDefault();
                        this.update('date');
                    } else if (previous && e.key==='Backspace' && !field.value) {
                        e.preventDefault();
                        previous.focus();
                    } else if (next && ['-',':','/',' ','.','T'].includes(e.key)) {
                        e.preventDefault();
                        if (field.value && field.selectionStart===field.selectionEnd) next.focus();
                    } else if (e.key==='ArrowUp' || e.key==='ArrowDown') {
                        if (id==='tsFraction') return;
                        e.preventDefault();
                        const min=i===1 || i===2 ? 1 : 0;
                        const max=[9999,12,daysInMonth(+read('tsYear'),+read('tsMonth')||1),23,59,59][i];
                        let value=field.value ? +field.value+(e.key==='ArrowUp'?1:-1) : min;
                        if (i===0 && !field.value) value=this.picker.today()[0];
                        field.value=pad(value>max ? min : value<min ? max : value,field.maxLength);
                        field.select();
                        this.invalidate('date');
                    }
                };
            });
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
        leave() {
            clearInterval(this.interval);
            if (this.picker.dialog.open) this.picker.dialog.close();
        }
        fill(values) {
            segments.forEach((id,i)=>{ $(id).value=values[i] || ''; });
        }
        paste(e) {
            if (!segments.includes(e.target.id)) return;
            const raw=e.clipboardData?.getData('text/plain').trim().normalize('NFKC');
            if (!raw) return;
            if (/^\d+$/.test(raw) && raw.length<=e.target.maxLength) return;
            e.preventDefault();
            const full=/^(\d{4})[-/](\d{1,2})[-/](\d{1,2})(?:[T ](\d{1,2}):(\d{1,2})(?::(\d{1,2})(?:\.(\d{1,9}))?)?)?$/.exec(raw)
                || /^(\d{4})(\d\d)(\d\d)(?:(\d\d)(\d\d)(\d\d))?$/.exec(raw);
            const time=/^(\d{1,2}):(\d{1,2})(?::(\d{1,2})(?:\.(\d{1,9}))?)?$/.exec(raw)
                || /^(\d\d)(\d\d)(\d\d)$/.exec(raw);
            if (full && e.target.id!=='tsFraction') {
                const rest=full[4] ? [pad(full[4]),pad(full[5]),pad(full[6]||0),full[7]] :
                    [...timeFields.map(read),read('tsFraction')];
                this.fill([full[1],pad(full[2]),pad(full[3]),...rest]);
            } else if (time && e.target.id!=='tsFraction') {
                this.fill([...dateFields.map(read),pad(time[1]),pad(time[2]),pad(time[3]||0),time[4]]);
            } else {
                warn('tsError','请粘贴日期、时间或完整日期时间，小数秒最多 9 位');
                return;
            }
            this.invalidate('date');
        }
        wallTime() {
            const [y,m,d]=dateFields.map(read);
            assert(y.length===4 && m && d,'请填写完整的年、月、日');
            const [h,minute,s]=timeFields.map(id=>pad(read(id)||0));
            assert(+h<24 && +minute<60 && +s<60,'小时应为 00–23，分和秒应为 00–59');
            const fraction=read('tsFraction');
            return y+'-'+pad(m)+'-'+pad(d)+' '+h+':'+minute+':'+s+(fraction ? '.'+fraction : '');
        }
        invalidate(from) {
            this.from=from;
            this.last=null;
            this.buttons.forEach(b=>{ b.disabled=true; $('ts-'+b.dataset.copy).textContent='—'; });
            if (from==='unix') this.fill([]);
            else $('tsInput').value='';
            warn('tsError');
        }
        update(from) {
            this.invalidate(from);
            try {
                const r=timestamp({...this.settings(),input:from==='unix' ? read('tsInput') : this.wallTime()});
                const parts=r.date.split(/[- :.]/);
                if (from==='unix') parts[6]=parts[6].replace(/0+$/,'');
                else {
                    parts[6]=read('tsFraction');
                    if (r.unit==='auto') $('tsUnit').value=BigInt(r.ns)%units.ms===0n ? 'ms' :
                        BigInt(r.ns)%units.us===0n ? 'us' : 'ns';
                    // 展示区仍按各单位向下取整，编辑框必须保留完整精度才能反向转换。
                    $('tsInput').value=preciseUnix(r.ns,read('tsUnit'));
                }
                this.fill(parts);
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
            this.pages={rtos:new RtosPage(post,toast),ota:new OtaPage(post,toast),bandwidth:new BandwidthPage(post,toast),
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
