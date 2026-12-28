// 每个脚本在新 Worker 中运行。宿主仅接受约定的数据，脚本不进入工作台的 JS 上下文。
(() => {
    'use strict';
    function runtime(userScript) {
        // Worker 独立于 WebView 桥接。页面 CSP 同时限制网络与脚本来源。
        for (const key of ['fetch','XMLHttpRequest','WebSocket','EventSource','WebTransport',
            'Worker','SharedWorker','BroadcastChannel','importScripts','indexedDB','caches',
            'postMessage','chrome','webkit','RTCPeerConnection']) {
            try { Object.defineProperty(self,key,{value:undefined,configurable:false}); } catch {}
        }
        self.onmessage = async ({data,ports}) => {
            self.onmessage = null;
            const send = ports[0].postMessage.bind(ports[0]);
            const lines = [], jobs = [];
            let testCount = 0;
            const text = value => {
                if (typeof value === 'string') return value;
                try { return JSON.stringify(value) ?? String(value); } catch { return String(value); }
            };
            const line = (type, label, error = '') => {
                if (lines.length >= 160) throw new Error('每段脚本最多记录 160 条结果');
                lines.push({type,label:String(label).slice(0,800),error:String(error).slice(0,400)});
            };
            const console = {};
            for (const level of ['log','info','warn','error','debug'])
                console[level] = (...args)=>line('log',args.map(text).join(' '));
            function plain(value) {
                if (!value || typeof value !== 'object') return false;
                const proto = Object.getPrototypeOf(value);
                return proto === null || proto === Object.prototype;
            }
            function empty(value) {
                if (typeof value === 'string' || Array.isArray(value)) return value.length === 0;
                if (value instanceof Map || value instanceof Set) return value.size === 0;
                if (plain(value)) return !Object.keys(value).length;
                throw new Error('empty 仅支持字符串、数组、普通对象、Map 和 Set');
            }
            function equal(a,b) {
                if (a === b) return true;
                if (!a || !b || typeof a !== 'object' || typeof b !== 'object' ||
                    Array.isArray(a) !== Array.isArray(b)) return false;
                if (a instanceof Date || b instanceof Date)
                    return a instanceof Date && b instanceof Date && a.getTime() === b.getTime();
                if (a instanceof RegExp || b instanceof RegExp)
                    return a instanceof RegExp && b instanceof RegExp && a.source === b.source && a.flags === b.flags;
                if (Array.isArray(a)) {
                    if (a.length !== b.length) return false;
                } else if (!plain(a) || !plain(b)) {
                    throw new Error('不支持对该类型进行深度比较');
                }
                const keys = Object.keys(a);
                return keys.length === Object.keys(b).length &&
                    keys.every(k=>Object.hasOwn(b,k) && equal(a[k],b[k]));
            }
            // 属性式断言拼错时也必须失败，避免读取 undefined 后被记为通过。
            const assertions = target => new Proxy(target,{
                get(obj,name,receiver) {
                    if (typeof name === 'string' && name !== 'then' && !Object.hasOwn(obj,name))
                        throw new Error('不支持的断言 '+name);
                    return Reflect.get(obj,name,receiver);
                }
            });
            function expect(value, message) {
                let negative = false, deep = false;
                const check = (pass, desc) => {
                    if (!!pass === negative) throw new Error(message || (negative ? '不应满足 ' : '期望 ') + desc);
                    negative = deep = false;
                    return api;
                };
                const api = assertions({
                    equal:v=>check(deep ? equal(v,value) : v === value,'值相等'),
                    eql:v=>check(equal(v,value),'内容相等'),
                    above:v=>check(value > v,'大于指定值'), below:v=>check(value < v,'小于指定值'),
                    least:v=>check(value >= v,'不小于指定值'), most:v=>check(value <= v,'不大于指定值'),
                    within:(a,b)=>check(value >= a && value <= b,'数值在指定范围内'),
                    lengthOf:v=>check(value?.length===v,'长度相等'),
                    match:re=>check(re.test(value),'符合正则表达式'),
                    oneOf:arr=>check(arr.includes(value),'属于指定集合'),
                    a:name=>check((Array.isArray(value) ? 'array' : value===null ? 'null' : typeof value) === name,'类型为 '+name),
                    include:v=>check(Array.isArray(value) ? value.some(t=>deep ? equal(t,v) : t===v) :
                        typeof value==='string' ? value.includes(v) : plain(value) && plain(v) &&
                        Object.keys(v).every(k=>Object.hasOwn(value,k) && equal(value[k],v[k])),'包含指定内容'),
                    property(key,...rest) {
                        const has = value != null && Object.hasOwn(value,key);
                        check(has && (!rest.length || (deep ? equal(value[key],rest[0]) : value[key]===rest[0])),
                            '包含字段 '+key+' 且取值符合预期');
                        return expect(has ? value[key] : undefined,message);
                    }
                });
                Object.assign(api,{equals:api.equal,eq:api.equal,eqls:api.eql,an:api.a,gt:api.above,lt:api.below,
                    greaterThan:api.above,lessThan:api.below,gte:api.least,lte:api.most,contain:api.include});
                for (const word of ['to','have','has','be','is','that','and','at','of','with','which','been','itself'])
                    api[word]=api;
                Object.defineProperties(api,{
                    not:{get(){ negative=!negative; return api; }},
                    deep:{get(){ deep=true; return api; }},
                    true:{get:()=>check(value===true,'true')}, false:{get:()=>check(value===false,'false')},
                    null:{get:()=>check(value===null,'null')}, undefined:{get:()=>check(value===undefined,'undefined')},
                    exist:{get:()=>check(value!=null,'值存在')}, ok:{get:()=>check(value,'真值')},
                    empty:{get:()=>check(empty(value),'空值')}
                });
                return api;
            }
            function fields(rows,writable) {
                const index = key => rows.findIndex(h=>h.key.toLowerCase()===String(key).toLowerCase());
                const api = {
                    get:key=>rows[index(key)]?.value, has:key=>index(key)>=0,
                    all:()=>rows.map(h=>({...h})), toObject:()=>Object.fromEntries(rows.map(h=>[h.key,h.value])),
                    each:fn=>api.all().forEach(fn)
                };
                if (writable) {
                    api.remove = key => { const i = index(key); if (i>=0) rows.splice(i,1); };
                    api.add = api.upsert = ({key,value}) => {
                        if (!key || value == null) throw new Error('请求头需要 key 和 value');
                        api.remove(key);
                        rows.push({key:String(key),value:String(value)});
                    };
                }
                return api;
            }
            const env = new Map(data.env), local = new Map(data.local);
            const replace = str => String(str).replace(/\{\{([^{}]+)\}\}/g,(m,k)=>local.get(k.trim()) ?? env.get(k.trim()) ?? m);
            function variables(map, parent) {
                const get = key=>map.get(String(key)) ?? parent?.get(String(key));
                return {
                    get, has:key=>get(key)!==undefined,
                    set(key,value) { map.set(String(key).trim(), text(value)); },
                    unset(key) { map.delete(String(key)); },
                    toObject:()=>Object.fromEntries([...(parent || []),...map]), replaceIn:replace
                };
            }
            const req=data.request, res=data.response;
            const pm = {
                info:{eventName:res ? 'test' : 'prerequest',requestName:req.name || ''},
                variables:variables(local,env), environment:variables(env),
                expect,
                request:{method:req.method,url:{toString:()=>replace(req.url)},
                    headers:fields(req.headers,!res),body:{mode:req.bodyType,raw:req.body}},
                test(name,fn) {
                    ++testCount;
                    const bad = err=>line('fail',name,err?.message || err);
                    const ok = ()=>line('pass',name);
                    try {
                        if (fn.length) throw new Error('异步测试请返回 Promise');
                        const result = fn();
                        if (result?.then) jobs.push(Promise.resolve(result).then(ok,bad));
                        else ok();
                    } catch (e) { bad(e); }
                    return pm;
                }
            };
            pm.test.skip = name=>{ ++testCount; line('skip',name); };
            pm.test.index = ()=>testCount;
            pm.globals = pm.collectionVariables = pm.environment;
            if (res) {
                const headers = fields(res.headers,false);
                const json = ()=>JSON.parse(res.body.replace(/^\uFEFF/,''));
                const verify = {
                    status:code=>expect(res.status,'实际状态码 '+res.status+'，预期 '+code).to.equal(code),
                    header:(key,...value)=>{ expect(headers.has(key),'缺少响应头 '+key).to.be.true;
                        if (value.length) expect(headers.get(key)).to.equal(value[0]); },
                    jsonBody:(...args)=>args.length ? expect(json()).to.have.property(...args) : json()
                };
                const be = assertions({});
                for (const [name,test] of Object.entries({ok:()=>res.status===200,success:()=>res.status>=200 && res.status<300,
                    successful:()=>res.status>=200 && res.status<300,json:()=>{json();return true;},withBody:()=>res.bytes>0,
                    clientError:()=>res.status>=400 && res.status<500,serverError:()=>res.status>=500}))
                    Object.defineProperty(be,name,{get(){expect(test(),'响应不符合 '+name).to.be.true;return be;}});
                pm.response = {code:res.status,status:res.reason,responseTime:res.elapsedMs,responseSize:res.bytes,
                    headers,text:()=>res.body,json,to:assertions({have:assertions(verify),be})};
            }
            try {
                await userScript(pm,console);
                while (jobs.length) await Promise.all(jobs.splice(0));
                send({env:[...env],local:[...local],headers:req.headers,lines});
            } catch (err) {
                send({error:String(err?.message || err).slice(0,500),lines});
            }
        };
    }

    // 限制返回值结构，禁止脚本构造原生消息、指定文件或改变请求地址。
    function verify(input) {
        const invalid = () => { throw new Error('脚本返回内容过大或格式错误'); };
        if (!input || !Array.isArray(input.lines) || input.lines.length > 160) invalid();
        const lines = input.lines.map(t=>{
            if (!t || !['pass','fail','skip','log'].includes(t.type) || typeof t.label !== 'string' || typeof t.error !== 'string') invalid();
            return {type:t.type,label:t.label.slice(0,800),error:t.error.slice(0,400)};
        });
        if (typeof input.error === 'string') return {lines,error:input.error.slice(0,500) || '脚本执行失败'};
        const bounded = list => {
            if (!Array.isArray(list) || list.length > 128) invalid();
            return list;
        };
        const vars = list => new Map(bounded(list).map(row=>{
            if (!Array.isArray(row) || typeof row[0] !== 'string' || !row[0].trim() ||
                row[0].length>128 || typeof row[1] !== 'string' || row[1].length>65536) invalid();
            return [row[0],row[1]];
        }));
        const headers = bounded(input.headers).map(h=>{
            if (!h || typeof h.key!=='string' || !h.key || h.key.length>256 ||
                typeof h.value!=='string' || h.value.length>16384) invalid();
            return {key:h.key,value:h.value,enabled:true};
        });
        return {env:vars(input.env),local:vars(input.local),headers,lines};
    }
    window.HttpScripts = {
        run(source,input,signal) {
            return new Promise((resolve,reject)=>{
                let worker, url, timer, port;
                const finish = (reason,output) => {
                    clearTimeout(timer);
                    signal.removeEventListener('abort',abort);
                    worker?.terminate();
                    port?.close();
                    if (url) URL.revokeObjectURL(url);
                    if (reason) reject(new Error(reason)); else resolve(output);
                };
                const abort = ()=>finish('已取消脚本');
                if (signal.aborted) return abort();
                signal.addEventListener('abort',abort,{once:true});
                try {
                    const blob = new Blob(['"use strict";\n(',runtime.toString(),')(async function(pm,console){\n',
                        source,'\n});'],{type:'text/javascript'});
                    url = URL.createObjectURL(blob);
                    worker = new Worker(url);
                    const channel = new MessageChannel();
                    port = channel.port1;
                    port.onmessage = event=>{
                        try { finish('',verify(event.data)); }
                        catch (e) { finish(e.message); }
                    };
                    port.onmessageerror = ()=>finish('无法读取脚本结果');
                    worker.onerror = event=>{
                        event.preventDefault();
                        const line = event.lineno - runtime.toString().split('\n').length - 1;
                        finish((line > 0 ? '第 '+line+' 行 · ' : '')+(event.message || '无法加载脚本'));
                    };
                    timer = setTimeout(()=>finish('脚本超时，已在 2 秒后停止'),2000);
                    worker.postMessage(input,[channel.port2]);
                } catch { finish('无法启动脚本，请检查运行环境'); }
            });
        }
    };
})();
