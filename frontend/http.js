// 原始请求由 Qt 发送。响应始终作为数据，只有用户启用的脚本在独立 Worker 中运行。
(() => {
    'use strict';
    const $ = key => document.getElementById('ht'+key);
    const node = (tag, text = '', className = '') => {
        const n = document.createElement(tag);
        n.className = className;
        n.textContent = text;
        return n;
    };
    const button = (label, run, kind = '') => {
        const b = node('button',label,kind);
        b.onclick = run;
        return b;
    };
    const remove = (label, run) => {
        const b = button('', run, 'icon');
        b.title = label;
        b.setAttribute('aria-label',label);
        const i = node('i');
        setIcon(i, 'trash');
        b.append(i);
        return b;
    };
    const field = (label, value = '', type = 'text') => {
        const f = node('input');
        f.type = type;
        f.autocomplete = 'off';
        f.setAttribute('aria-label', label);
        f.spellcheck = false;
        f.value = value;
        return f;
    };
    const fail = text => { throw new Error(text); };
    const blank = () => ({key:'',value:'',enabled:true});
    const used = r => r.key || r.value;
    const placeholder = /\{\{([^{}\r\n]{1,128})\}\}/g;
    const formPart = text => new URLSearchParams([['',text]]).toString().slice(1);
    // 只编码字面量，保留占位符给 resolve()，让变量值在实际发送前编码一次。
    const encodeField = text => text.split(placeholder).map((s,i)=>i%2 ? '{{'+s+'}}' : formPart(s)).join('');
    const pairList = text => Array.from(new URLSearchParams(text.replace(placeholder,formPart)),
        ([key,value])=>({key,value,enabled:true}));
    const query = url => {
        const target = url.split('#',1)[0], start = target.indexOf('?');
        return start < 0 ? [] : pairList(target.slice(start+1));
    };
    const encodePairs = rows => rows.filter(r=>r.enabled && used(r))
        .map(r=>encodeField(r.key)+'='+encodeField(r.value)).join('&');
    const withQuery = (url, rows) => {
        const base = url.split(/[?#]/,1)[0], at = url.indexOf('#'), params = encodePairs(rows);
        return base + (params ? '?' + params : '') + (at < 0 ? '' : url.slice(at));
    };
    const limit = 512*1024 - 64;
    const transferNote = '认证及常见敏感字段会被替换。文件须重新选择。脚本按原文保存，请检查脚本和正文中的密钥。';
    const formMethods = method => !['GET','HEAD'].includes(method);
    const jsonParts = /"(?:\\.|[^"\\])*"|\{\{[^{}\r\n]{1,128}\}\}/g;
    // 仅验证语法，不把数字转成 JS Number 再输出。保留原始字面量、键顺序和重复键。
    function prettyJson(raw, template = false) {
        const check = template ? raw.replace(jsonParts, t => t.startsWith('"') ? t : 'null') : raw;
        JSON.parse(check.replace(/^\uFEFF/,''));
        let depth = 0, previous = '', result = '';
        for (const [part] of raw.matchAll(/"(?:\\.|[^"\\])*"|\{\{[^{}\r\n]{1,128}\}\}|[{}\[\],:]|[^\s{}\[\],:"]+/g)) {
            const open = previous === '{' || previous === '[';
            const close = part === '}' || part === ']';
            if (close) --depth;
            if (close !== open || previous === ',') result += '\n' + '  '.repeat(depth);
            if ((part === '{' || part === '[') && ++depth > 80) fail('JSON 嵌套过深');
            result += part === ':' ? ': ' : part;
            if (result.length > 4*1024*1024) fail('格式化结果过大');
            previous = part;
        }
        return result;
    }
    function toggle(group, active) {
        for (const b of $(group).querySelectorAll('[data-tab]')) {
            const on = b.dataset.tab === active;
            b.setAttribute('aria-pressed',String(on));
            b.classList.toggle('on',on);
        }
    }

    window.HttpStudio = class HttpStudio {
        constructor(post, toast, size) {
            this.bridgePost = post;
            this.toast = toast;
            this.size = size;
            this.root = document.getElementById('http');
            this.post = (action, props = {}) => {
                const request = {...props,action};
                const max = action === 'send' ? 7*1024*1024 - 64 : limit;
                if (JSON.stringify(request).length > max) fail('内容太大，请缩短请求、正文或集合后重试');
                post('http',request);
            };
            this.items = [];
            this.history = [];
            this.environments = [{name:'默认环境',rows:[]}];
            this.setEnvironment(0);
            $('Environment').onchange = () => {
                const value = $('Environment').value;
                if (value === 'manage') {
                    $('Environment').value = String(this.environment);
                    this.manageEnvironment();
                } else this.setEnvironment(Number(value));
            };
            this.responseView = 'pretty';
            this.serial = 0;
            this.fileSerial = 0;
            this.revision = null;
            this.active = '';
            $('Keys').textContent = wtKeys.label('Ctrl + Enter');
            $('Send').title = wtKeys.label('发送请求 · Ctrl + Enter');
            $('Save').title = wtKeys.label('收藏当前请求 · Ctrl + S');
            $('Find').title = wtKeys.label('在响应中查找 · Ctrl + F');
            $('Library').title = '管理收藏、导入和导出 Postman 集合';
            $('Send').onclick = () => this.safely(()=>this.send());
            $('Download').onclick = () => this.safely(()=>this.send(true));
            $('Url').oninput = () => {
                this.params = query($('Url').value);
                if (this.tab === 'params') this.pairs('params');
                this.counts();
            };
            $('Url').onkeydown = e => {
                if (e.key === 'Enter' && !e.isComposing && !this.active) {
                    e.preventDefault();
                    $('Send').click();
                }
            };
            $('Method').onchange = () => this.changeMethod();
            $('Kind').onchange = () => this.body();
            $('AuthType').onchange = () => this.auth();
            for (const b of $('Stages').querySelectorAll('[data-tab]')) b.onclick = () => this.stage(b.dataset.tab);
            for (const key of ['Pre','Test','Enable']) $(key).oninput = ()=>this.counts();
            $('Api').onclick = () => this.scriptHelp();
            $('Format').onclick = () => this.safely(()=>{
                try { $('Body').value = prettyJson($('Body').value,true); }
                catch (e) { fail(e instanceof SyntaxError ? '正文不是有效 JSON，请检查后再格式化' : e.message); }
            });
            $('New').onclick = () => this.load({});
            $('Save').onclick = () => this.safely(()=>this.save());
            $('History').onclick = () => this.library(true);
            $('Library').onclick = () => this.library(false);
            $('Curl').onclick = () => this.curl();
            $('Dismiss').onclick = () => $('Dialog').close();
            $('Dialog').oncancel = event => { if (this.batch) event.preventDefault(); };
            $('Dialog').onclose = () => {
                if ($('Dialog').open) return;
                if (this.batch) this.stopBatch();
                $('DialogBody').replaceChildren();
                $('DialogButtons').replaceChildren();
            };
            for (const b of $('Tabs').querySelectorAll('[data-tab]')) b.onclick = () => this.select(b.dataset.tab);
            for (const b of $('Views').querySelectorAll('[data-tab]')) b.onclick = () => {
                this.responseView = b.dataset.tab;
                this.render();
            };
            $('Add').onclick = () => {
                const name = this.tab === 'body' ? this.kind() : this.tab;
                const rows = this[name];
                if (rows.length >= 128) return toast('最多添加 128 行',true);
                if (name === 'multipart') {
                    rows.push(this.part({type:'text'}));
                    return this.files(true);
                }
                rows.push(blank());
                this.pairs(name,true);
            };
            $('File').onclick = () => this.post('saveResponse',{id:this.response.id});
            $('Copy').onclick = () => this.safely(()=>{
                const text = $('Result').value;
                if (JSON.stringify(text).length < limit - 100) this.post('copy',{text});
                else if (this.responseView==='tests') fail('测试记录过长，请选择需要的内容复制');
                else this.post('copyResponse',{id:this.response.id});
            });
            $('Find').onclick = () => this.search(true);
            $('EndFind').onclick = () => this.search(false);
            $('Search').oninput = () => this.find(0);
            $('Search').onkeydown = e => {
                if (e.key === 'Enter') { e.preventDefault(); this.find(e.shiftKey ? -1 : 1); }
            };
            $('Prev').onclick = () => this.find(-1);
            $('Next').onclick = () => this.find(1);
            this.layout();
            this.load({});
        }

        open() {
            this.post('load');
        }
        safely(run) {
            try { run(); }
            catch (err) {
                if ($('Dialog').open) {
                    $('DialogError').textContent = err.message;
                    $('DialogError').hidden = false;
                } else this.toast(err.message,true);
            }
        }
        settings() {
            return {method:$('Method').value,tab:this.tab,bodyType:this.kind(),authType:$('AuthType').value,
                headerCount:this.headers.filter(used).length,paramCount:this.params.filter(used).length,
                timeoutMs:Number($('Timeout').value),followRedirects:$('Follow').checked,
                collectionCount:this.items.length,historyCount:this.history.length,view:this.responseView,
                environmentCount:this.environments.length,environmentIndex:this.environment,
                variableCount:this.vars.filter(v=>v.enabled && v.key.trim()).length,
                batchRunning:!!this.batch,batchCompleted:this.batchReport?.results.length || 0,
                batchTotal:this.batchReport?.total || 0,batchFailed:this.batchReport?.results.filter(r=>r.outcome==='failed').length || 0,
                scriptsEnabled:$('Enable').checked,preScript:!!$('Pre').value.trim(),testScript:!!$('Test').value.trim(),
                multipartCount:this.kind()==='multipart' ? this.multipart.filter(p=>p.enabled && p.key).length : 0,
                testsPassed:this.report.filter(t=>t.type==='pass').length,testsFailed:this.report.filter(t=>t.type==='fail').length};
        }
        load(item, index = -1) {
            if (this.active) return this.toast('请先取消或等待当前请求完成',true);
            this.index = index;
            this.name = item.name || '';
            $('Name').textContent = this.name || '新请求';
            $('Method').value = item.method || 'GET';
            $('Url').value = item.url || '';
            this.params = query($('Url').value);
            this.headers = (item.headers || []).map(h=>({...h}));
            $('Kind').value = item.bodyType || 'none';
            this.form = item.bodyType === 'form' ? pairList(item.body) : [];
            if (this.multipart?.some(p=>p.fileId)) this.post('releaseFiles');
            this.multipart = (item.parts || []).map(p=>this.part(p));
            $('Pre').value = item.preScript || '';
            $('Test').value = item.testScript || '';
            $('Enable').checked = false;
            this.stage(item.testScript && !item.preScript ? 'test' : 'pre');
            this.report = [];
            this.responseView = 'pretty';
            $('Body').value = item.bodyType === 'form' ? '' : item.body || '';
            $('AuthType').value = item.auth?.type || 'none';
            $('User').value = item.auth?.username || '';
            $('Pass').value = item.auth?.password || '';
            $('Token').value = item.auth?.token || '';
            $('Timeout').value = item.timeoutMs || 15000;
            $('Follow').checked = item.followRedirects !== false;
            this.changeMethod();
            this.select(item.testScript || item.preScript ? 'scripts' : this.kind() === 'none' ? 'params' : 'body');
            this.response = null;
            this.search(false);
            this.render();
            if ($('Dialog').open) $('Dialog').close();
        }
        kind() { return formMethods($('Method').value) ? $('Kind').value : 'none'; }
        changeMethod() {
            const method = $('Method').value;
            $('Method').dataset.color = method === 'DELETE' ? 'delete' : formMethods(method) ? 'write' : 'read';
            const body = $('Tabs').querySelector('[data-tab="body"]');
            body.disabled = !formMethods(method);
            body.title = body.disabled ? method + ' 请求不发送正文' : '';
            if (body.disabled && this.tab === 'body') this.select('params');
            this.counts();
        }
        counts() {
            const totals = {params:this.params,headers:this.headers,vars:this.vars};
            for (const [key,rows] of Object.entries(totals)) {
                const n = rows.filter(r=>used(r) && r.enabled !== false).length;
                $('Tabs').querySelector('[data-tab="'+key+'"] span').textContent = n || '';
            }
            for (const [key,enabled] of [['auth',$('AuthType').value !== 'none'],['body',this.kind() !== 'none']])
                $('Tabs').querySelector('[data-tab="'+key+'"] span').textContent = enabled ? '•' : '';
            const scripts = $('Tabs').querySelector('[data-tab="scripts"] span');
            scripts.textContent = $('Pre').value.trim() || $('Test').value.trim() ? $('Enable').checked ? '已启用' : '已关闭' : '';
            scripts.classList.toggle('ht-disabled',!$('Enable').checked);
        }
        select(tab) {
            this.tab = tab;
            toggle('Tabs',tab);
            const pairs = ['vars','params','headers'].includes(tab);
            $('Pairs').hidden = !pairs;
            $('Auth').hidden = tab !== 'auth';
            $('Options').hidden = tab !== 'options';
            $('Scripts').hidden = tab !== 'scripts';
            $('Payload').hidden = tab !== 'body';
            $('Add').hidden = !pairs;
            if (pairs) this.pairs(tab);
            if (tab === 'body') this.body();
            if (tab === 'auth') this.auth();
            this.counts();
        }
        body() {
            const kind = this.kind();
            $('Add').hidden = $('Form').hidden = !['form','multipart'].includes(kind);
            $('Body').hidden = !['text','json'].includes(kind);
            $('Format').hidden = kind !== 'json';
            $('Mime').textContent = {none:'不发送请求体',text:'text/plain',json:'application/json',
                form:'application/x-www-form-urlencoded',multipart:'multipart/form-data · 单文件 16 MiB，合计 32 MiB'}[kind];
            if (kind === 'form') this.pairs('form');
            else if (kind === 'multipart') this.files();
            else $('Body').placeholder = kind === 'json' ? '输入 JSON 正文' : '输入纯文本正文';
            this.counts();
        }
        stage(tab) {
            toggle('Stages',tab);
            $('Pre').hidden = tab !== 'pre';
            $('Test').hidden = tab !== 'test';
        }
        scriptHelp() {
            this.dialog('脚本接口');
            for (const [title,info] of [
                ['请求前','pm.request.headers.upsert({key, value}) 可设置请求头，remove(key) 可移除。用 pm.variables.set(key, value) 设置本次请求的变量。'],
                ['响应后','pm.response 提供 code、responseTime、headers.get(key)、json() 和 text()。用 pm.test(name, fn) 注册测试，在函数中使用 pm.expect(value).to.eql(expected) 或 pm.response.to.have.status(code)。'],
                ['变量和记录','pm.environment 的 get、set、unset 对当前窗口生效。collectionVariables 和 globals 在这里共用窗口变量。console.log 输出到「测试」。'],
                ['执行范围','请只启用可信脚本。脚本可读取当前变量、请求头和报文。每段限时 2 秒，不支持外部包、额外网络请求或访问本机文件。收藏、历史和导入重新打开时均需手动启用。']
            ]) $('DialogBody').append(node('strong',title),node('p',info,'ht-muted'));
            this.action('知道了',()=>$('Dialog').close(),true);
        }
        part(item = {}) {
            return {row:'part'+(++this.fileSerial),key:item.key || '',value:item.value || '',
                enabled:item.enabled!==false,type:item.type || 'file',contentType:item.contentType || ''};
        }
        files(focus = false) {
            const rows = this.multipart;
            if (!rows.length) rows.push(this.part());
            const table = node('div','','ht-table ht-parts');
            const titles = node('div','','ht-line');
            for (const title of ['','字段名','类型','值或文件','媒体类型','']) titles.append(node('span',title));
            table.append(titles);
            rows.forEach((p,index)=>{
                const line = node('div','','ht-line');
                const n = ' '+(index+1);
                const enable = field('启用字段'+n,'','checkbox');
                enable.checked = p.enabled;
                enable.onchange = ()=>{ p.enabled = enable.checked; };
                const edit = (prop,label,placeholder,max) => {
                    const f = prop === 'value' ? node('textarea') : field(label+n,p[prop]);
                    if (prop === 'value') {
                        f.setAttribute('aria-label',label+n);
                        f.value = p.value;
                        f.spellcheck = false;
                        f.rows = 1;
                    }
                    f.placeholder = placeholder;
                    f.maxLength = max;
                    f.oninput = ()=>{p[prop] = f.value;};
                    return f;
                };
                const type = node('select');
                type.setAttribute('aria-label','字段类型'+n);
                type.add(new Option('文件','file'));
                type.add(new Option('文本','text'));
                type.value = p.type;
                const release = ()=>{
                    if (p.fileId) this.post('releaseFile',{fileId:p.fileId});
                    delete p.fileId;
                    delete p.fileName;
                };
                type.onchange = ()=>{
                    release();
                    p.type = type.value;
                    p.value = p.contentType = '';
                    this.files();
                };
                const value = p.type === 'text' ? edit('value','文本值','输入值或变量',1024*1024) :
                    button(p.fileId ? p.fileName+' · '+this.size(p.bytes) : '选择文件',()=>{
                        this.post('chooseFile',{row:p.row,fileId:p.fileId});
                    },'quiet ht-picker');
                if (p.type==='file') value.title = p.fileName || '选择本机文件，发送选择时的内容';
                line.append(enable,edit('key','字段名','字段名',256),type,value,
                    edit('contentType','媒体类型','自动',256),remove('删除字段'+n,()=>{
                        release();
                        rows.splice(index,1);
                        this.files();
                    }));
                table.append(line);
            });
            $('Form').replaceChildren(table);
            if (focus) table.lastChild.children[1].focus();
        }
        chosen(m) {
            if (m.error) return this.toast(m.error,true);
            if (!m.fileId) return;
            const part = this.multipart.find(p=>p.row===m.row && p.type==='file');
            if (!part) return this.post('releaseFile',{fileId:m.fileId});
            Object.assign(part,{fileId:m.fileId,fileName:m.fileName,bytes:m.bytes});
            if (this.kind()==='multipart') this.files();
        }
        auth() {
            const name = $('AuthType').value;
            $('Token').parentElement.hidden = name !== 'bearer';
            $('User').parentElement.hidden = $('Pass').parentElement.hidden = name !== 'basic';
            this.counts();
        }
        pairs(name, focus = false) {
            const rows = this[name], host = name === 'form' ? $('Form') : $('Pairs');
            if (name === 'params' && rows.length > 128) {
                $('Add').hidden = true;
                host.replaceChildren(node('p','参数超过 128 项，请直接编辑地址。发送时会使用完整地址。','ht-muted'));
                return;
            }
            $('Add').hidden = false;
            const labels = {params:'参数名',headers:'请求头名称',vars:'变量名',form:'字段名'};
            const table = node('div','','ht-table');
            const titles = node('div','','ht-line');
            titles.append(node('span'), node('span',labels[name]), node('span',name === 'vars' ? '值 · 本窗口有效' : '值'),node('span'));
            table.append(titles);
            if (!rows.length) rows.push(blank());
            const sync = () => {
                if (name === 'params') $('Url').value = withQuery($('Url').value,rows);
                this.counts();
            };
            rows.forEach((row,i) => {
                const line = node('div','','ht-line');
                const enabled = field('启用第 '+(i+1)+' 行','','checkbox');
                const key = field(labels[name]+' '+(i+1),row.key);
                const value = field('值 '+(i+1),row.value,name === 'vars' ? 'password' : 'text');
                enabled.checked = row.enabled !== false;
                key.placeholder = labels[name];
                value.placeholder = name === 'vars' ? '变量值' : '输入值';
                enabled.onchange = () => { row.enabled = enabled.checked; sync(); };
                key.oninput = () => { row.key = key.value; sync(); };
                value.oninput = () => { row.value = value.value; sync(); };
                line.append(enabled,key,value,remove('删除第 '+(i+1)+' 行',()=>{
                    rows.splice(i,1);
                    sync();
                    this.pairs(name);
                }));
                table.append(line);
            });
            host.replaceChildren();
            if (name === 'vars') host.append(node('p','用 {{变量名}} 引用当前环境的值。在顶栏切换或管理环境，关闭窗口后清空。','ht-muted'));
            host.append(table);
            if (focus) table.lastChild.children[1].focus();
        }

        draft() {
            const method = $('Method').value, url = $('Url').value.trim(), bodyType = this.kind();
            if (!url) { $('Url').focus(); fail('请填写请求地址'); }
            if (this.headers.some(h=>h.enabled && !h.key && h.value)) fail('请填写请求头名称');
            const type = $('AuthType').value, auth = {type};
            if (type === 'basic') Object.assign(auth,{username:$('User').value,password:$('Pass').value});
            if (type === 'bearer') auth.token = $('Token').value;
            const timeoutMs = Number($('Timeout').value);
            if (!Number.isInteger(timeoutMs) || timeoutMs < 100 || timeoutMs > 120000)
                fail('请求超时请填写 100 至 120000 毫秒');
            return {
                name:this.name, method,url,headers:this.headers.filter(h=>h.key.trim()).map(h=>({...h})),
                bodyType,body:bodyType==='form' ? encodePairs(this.form) : ['none','multipart'].includes(bodyType) ? '' : $('Body').value,
                parts:bodyType==='multipart' ? this.multipart.filter(p=>used(p) || p.fileId).map(p=>({...p})) : [],
                preScript:$('Pre').value,testScript:$('Test').value,
                auth,timeoutMs,followRedirects:$('Follow').checked
            };
        }
        persistent(item) {
            return {...HttpTransfer.sanitize(item),timeoutMs:item.timeoutMs || 15000,followRedirects:item.followRedirects !== false};
        }
        get vars() { return this.environments[this.environment].rows; }
        set vars(rows) { this.environments[this.environment].rows = rows; }
        setEnvironment(index) {
            const select = $('Environment');
            if (this.active || this.batch || !this.environments[index]) {
                select.value = String(this.environment);
                return;
            }
            this.environment = index;
            select.replaceChildren(...this.environments.map((env,i)=>new Option(env.name,String(i))),
                new Option('管理环境…','manage'));
            select.value = String(index);
            select.title = '当前环境 · '+this.environments[index].name;
            if (this.tab === 'vars') this.pairs('vars');
            if (this.tab) this.counts();
        }
        manageEnvironment() {
            const env = this.environments[this.environment];
            this.dialog('管理环境');
            const name = field('环境名称',env.name);
            name.maxLength = 32;
            name.placeholder = '输入环境名称';
            const label = node('label','名称');
            label.append(name);
            $('DialogBody').append(label,node('p','切换环境时分别保留变量和脚本写入的值。环境只在本窗口有效，关闭后清空。','ht-muted'));
            const save = mode => {
                const value = name.value.trim();
                if (!value) fail('请输入环境名称');
                if (this.environments.some(e=>e.name===value && (mode!=='rename' || e!==env))) fail('环境名称已存在');
                if (mode==='rename') env.name = value;
                else {
                    if (this.environments.length >= 20) fail('最多同时使用 20 个环境');
                    this.environments.push({name:value,rows:mode==='copy' ? env.rows.map(r=>({...r})) : []});
                }
                this.setEnvironment(mode==='rename' ? this.environment : this.environments.length-1);
                $('Dialog').close();
                this.select('vars');
            };
            this.action('删除当前环境',()=>{
                this.dialog('删除环境');
                $('DialogBody').append(node('p','确定删除「'+env.name+'」及其中的变量？删除后无法恢复。'));
                this.action('取消',()=>this.manageEnvironment());
                this.action('确认删除',()=>{
                    this.environments.splice(this.environment,1);
                    this.setEnvironment(0);
                    $('Dialog').close();
                },true);
            }).disabled = this.environments.length===1;
            this.action('重命名',()=>save('rename'));
            this.action('复制为新环境',()=>save('copy'));
            this.action('新建空白环境',()=>save('new'),true);
            name.focus();
            name.select();
        }
        variables() {
            const values = new Map();
            for (const v of this.vars.filter(row=>row.enabled && used(row))) {
                const key = v.key.trim();
                if (!key || values.has(key)) fail('变量名不能为空或重复');
                values.set(key,v.value);
            }
            return values;
        }
        resolve(item, values, cli = false) {
            let budget = cli ? limit : 4*1024*1024;
            const lookup = key => {
                if (!values.has(key.trim())) fail('请先在“变量”中设置 '+key.trim().slice(0,64));
                const value = values.get(key.trim());
                budget -= value.length;
                if (budget < 0) fail('变量展开后请求过大');
                return value;
            };
            const apply = (text, encode = false) => text.replace(placeholder, (_,key)=>
                encode ? encodeURIComponent(lookup(key)) : lookup(key));
            const parts = item.url.split('?');
            const path = parts.shift();
            const authority = path.match(/^https?:\/\/[^/]+/i)?.[0] || '';
            const url = path.replace(placeholder, (_,key,index) =>
                !index || index < authority.length ? lookup(key) : encodeURIComponent(lookup(key))) +
                (parts.length ? '?' + apply(parts.join('?'),true) : '');
            const headers = item.headers.filter(h=>h.enabled && (item.bodyType!=='multipart' ||
                h.key.trim().toLowerCase()!=='content-type')).map(h=>({key:h.key.trim(),value:apply(h.value)}));
            const auth = {...item.auth};
            for (const key of ['token','password','username']) if (auth[key]) auth[key] = apply(auth[key]);
            let body;
            if (item.bodyType === 'json') {
                body = item.body.replace(jsonParts, part => {
                    if (part.startsWith('"'))
                        return part.replace(placeholder, (_,key)=>JSON.stringify(lookup(key)).slice(1,-1));
                    const value = lookup(part.slice(2,-2));
                    try { JSON.parse(value); } catch { fail('未加引号的变量需填写合法 JSON 值'); }
                    return value;
                });
                try { JSON.parse(body); } catch { fail('JSON 格式错误，请检查正文和变量'); }
            } else body = apply(item.body,item.bodyType === 'form');
            const fields = [];
            if (item.bodyType==='multipart') {
                const encoder = new TextEncoder();
                let textBytes = 0;
                for (const p of item.parts.filter(p=>p.enabled)) {
                    const part = {key:apply(p.key),type:p.type};
                    if (p.contentType) part.contentType = p.contentType.trim();
                    if (p.type==='file' && cli) {
                        part.fileName = p.fileName;
                        part.dataBase64 = p.dataBase64;
                    } else if (p.type==='file') {
                        if (!p.fileId) fail('请为字段 '+p.key+' 选择文件');
                        part.fileId = p.fileId;
                    } else if (p.type==='text') {
                        part.value = apply(p.value);
                        textBytes += encoder.encode(part.value).length;
                        if (textBytes > 1024*1024) fail('表单文本总计不能超过 1 MiB');
                    }
                    else fail('表单字段类型应为 text 或 file');
                    fields.push(part);
                }
                if (!fields.length) fail('请至少添加一个已启用的 multipart 字段');
            }
            return {method:item.method,url,headers,auth,body,bodyType:item.bodyType,parts:fields,
                followRedirects:item.followRedirects,timeoutMs:item.timeoutMs};
        }
        checkPlan({items,rows,variables}, scripts = true, cli = true) {
            // 预检只展开不依赖脚本的值。执行期间仍须检查脚本产生的新变量和请求头。
            let dynamic = false;
            for (const [round,row] of rows.entries()) {
                // 表格允许数字和布尔值，执行时与 CLI 一样均以字符串参与替换。
                const values = new Map(Object.entries({...variables,...row}).map(([k,v])=>[k,String(v)]));
                for (const [i,item] of items.entries()) {
                    dynamic ||= scripts && !!item.preScript?.trim();
                    try {
                        if (!round) {
                            const names = new Set();
                            for (const header of item.headers) {
                                if (!header.enabled) continue;
                                const key = header.key.toLowerCase();
                                if (names.has(key)) fail('请求头名称不能重复');
                                names.add(key);
                            }
                            if (dynamic && item.bodyType==='json') {
                                try { JSON.parse(item.body.replace(jsonParts,t=>t.startsWith('"') ? t : 'null')); }
                                catch { fail('JSON 模板格式无效'); }
                            }
                        }
                        if (!dynamic) HttpTransfer.validateResolved(this.resolve(item,values,cli));
                    } catch (e) { fail('第 '+(round+1)+' 轮，第 '+(i+1)+' 个请求 · '+e.message); }
                    dynamic ||= scripts && !!item.testScript?.trim();
                }
                if (dynamic) break;
            }
        }
        // 命令行请求只接触标准输入传来的字段；不复用编辑器变量、附件、历史或认证。
        async cliScript(message) {
            const {id,stage,request} = message;
            const pre = stage === 'pre';
            const reply = {id,stage,tests:[]};
            const send = data=>this.bridgePost('cliHttpResult',data);
            try {
                if (stage === 'collection') {
                    Object.assign(reply,HttpTransfer.planCollection(request));
                    if (new TextEncoder().encode(JSON.stringify(reply)).length > limit-256)
                        fail('展开集合后超过 512 KiB，请拆分请求');
                    this.checkPlan(reply);
                    return send(reply);
                }
                if (!pre && stage !== 'test') fail('未知脚本阶段');
                const env = new Map(), local = new Map();
                if (pre) {
                    for (const [key,value] of Object.entries(message.collectionRow ?? {})) local.set(key,value);
                    const vars = request.variables ?? {};
                    if (typeof vars !== 'object' || Array.isArray(vars) || Object.keys(vars).length>128)
                        fail('variables 应为不超过 128 项的对象');
                    for (const [key,value] of Object.entries(vars)) {
                        if (!key.trim() || key.length>128 || !['number','string','boolean'].includes(typeof value))
                            fail('命令行变量需要名称和字符串、数值或布尔值');
                        env.set(key,String(value));
                    }
                } else {
                    for (const [k,v] of message.context.env) env.set(k,v);
                    for (const [k,v] of message.context.local) local.set(k,v);
                }
                const source = (pre ? request.preScript : message.testScript) ?? '';
                if (typeof source!=='string' || source.length>32768 ||
                    (pre && request.testScript!==undefined && (typeof request.testScript!=='string' || request.testScript.length>32768)))
                    fail('每段脚本须为不超过 32768 个字符的文本');
                const item = {method:request.method,url:request.url,name:String((pre ? request.name : message.context.name) || '').slice(0,256),
                    bodyType:request.bodyType ?? 'none',body:request.body ?? '',
                    auth:request.auth ?? {type:'none'},timeoutMs:request.timeoutMs,followRedirects:request.followRedirects,
                    headers:(request.headers ?? []).filter(h=>h.enabled!==false).map(h=>({key:h.key,value:h.value,enabled:true})),
                    parts:(request.parts ?? []).filter(p=>p.enabled!==false).map(p=>({...p,enabled:true}))};
                if (typeof item.url!=='string' || !item.url || typeof item.body!=='string' ||
                    typeof item.auth!=='object' || Array.isArray(item.auth)) fail('请求参数错误');
                let result = {env,local,headers:item.headers,lines:[]};
                if (source.trim()) {
                    const input = {request:{method:item.method,url:item.url,name:item.name,bodyType:item.bodyType,
                        body:item.body,headers:item.headers},response:message.response,env:[...env],local:[...local]};
                    result = await HttpScripts.run(source,input,new AbortController().signal);
                    const label = pre ? '请求前' : '响应后';
                    reply.tests = result.lines.map(t=>({...t,stage:label}));
                    if (result.error) fail(label+'脚本错误 · '+result.error);
                    if (reply.tests.some(t=>t.type==='fail')) fail(label+'测试未通过');
                }
                if (pre) {
                    item.headers = result.headers;
                    reply.request = this.resolve(item,new Map([...result.env,...result.local]),true);
                    reply.context = {name:item.name,env:[...result.env],local:[...result.local]};
                }
                if (message.collectionRow) reply.variables = Object.fromEntries(result.env);
                if (new TextEncoder().encode(JSON.stringify(reply)).length > limit-256)
                    fail('脚本结果和请求合计过大');
                send(reply);
            } catch (e) {
                const error = String(e.message || '脚本执行失败').slice(0,512);
                send({id,stage,error,tests:JSON.stringify(reply.tests).length < limit-8192 ? reply.tests : []});
            }
        }
        async script(flow,response) {
            const stage = response ? '响应后' : '请求前';
            const source = response ? flow.draft.testScript : flow.draft.preScript;
            const data = response ? flow.data : flow.draft;
            const request = {name:flow.draft.name,method:data.method,url:data.url,bodyType:data.bodyType,
                body:data.body,headers:data.headers.filter(h=>h.enabled!==false).map(h=>({key:h.key,value:h.value}))};
            flow.controller = new AbortController();
            this.render();
            try {
                const result = await HttpScripts.run(source,{request,response,env:[...flow.env],local:[...flow.local]},
                    flow.controller.signal);
                this.report.push(...result.lines.map(line=>({...line,stage})));
                if (result.error) fail(result.error);
                if (!response && result.lines.some(t=>t.type==='fail')) {
                    const err = new Error('请求前测试未通过，已停止发送');
                    err.reported = true;
                    throw err;
                }
                if (!result.lines.length) this.report.push({type:'log',label:'脚本执行完成',stage});
                const disabled = this.vars.filter(r=>!r.enabled && !result.env.has(r.key.trim()));
                if (disabled.length + result.env.size > 128) fail('变量超过 128 项');
                flow.local = result.local;
                flow.env = result.env;
                this.vars = [...result.env].map(([key,value])=>({key,value,enabled:true})).concat(disabled);
                if (this.tab === 'vars') this.pairs('vars');
                this.counts();
                if (!response) flow.draft.headers = result.headers;
            } catch (err) {
                if (err.reported) throw err;
                this.report.push({stage,type:'fail',label:'脚本未完成',error:err.message});
                throw new Error(stage+'脚本错误 · '+err.message);
            } finally {
                flow.controller = null;
            }
        }
        send(download = false) {
            if (this.batch) return;
            if (this.active) {
                if (this.flow.controller) return this.flow.controller.abort();
                return this.post('cancel',{id:this.active});
            }
            const draft = this.draft(), snapshot = this.persistent(draft);
            const env = this.variables();
            this.startRequest(draft,snapshot,env,$('Enable').checked,download);
        }
        startRequest(draft,snapshot,env,enabled,download,local = new Map()) {
            const id = 'r'+Date.now()+'-'+(++this.serial);
            this.flow = {id,draft,snapshot,env,local,enabled,download};
            this.active = id;
            this.response = null;
            this.report = [];
            this.responseView = 'pretty';
            this.zoom('');
            this.search(false);
            this.dispatch(this.flow);
        }
        async dispatch(flow) {
            const {draft,id} = flow;
            try {
                if (flow.enabled && draft.preScript?.trim()) await this.script(flow);
                const data = this.resolve(draft,new Map([...flow.env,...flow.local]));
                flow.data = data;
                this.render();
                this.post('send',{...data,id,...(flow.download ? {download:true} : {})});
                if (flow.download) return;
                if (this.active === id) this.guard = setTimeout(()=>{
                    if (this.active !== id) return;
                    this.receive({action:'response',id,error:'请求超时，请重试',status:0,elapsedMs:data.timeoutMs+3000,bytes:0});
                    this.post('cancel',{id});
                },data.timeoutMs+3000);
            } catch (err) {
                this.finish({id,error:err.message,status:0,elapsedMs:0,bytes:0});
            }
        }
        async completed(m) {
            clearTimeout(this.guard);
            const flow = this.flow;
            if (flow.enabled && flow.draft.testScript?.trim() && m.status && !m.error) {
                if (m.downloaded) {
                    this.report.push({stage:'响应后',type:'skip',label:'下载模式不载入正文，已跳过脚本'});
                } else if (m.truncated) {
                    this.report.push({stage:'响应后',type:'skip',label:'响应被截断，已跳过脚本'});
                    m.scriptError = '响应被截断，已跳过脚本';
                } else {
                    try { await this.script(flow,m); }
                    catch (err) { m.scriptError = err.message; }
                }
            }
            this.history.unshift({...flow.snapshot,status:m.status || 0,elapsedMs:m.elapsedMs || 0});
            this.history.length = Math.min(this.history.length,40);
            this.finish(m);
        }
        finish(m) {
            this.active = '';
            this.flow = null;
            if (this.batch) return this.recordStep(m);
            this.response = m;
            if (this.report.some(t=>t.type==='fail')) this.responseView = 'tests';
            this.render();
        }
        receive(m) {
            if (m.action === 'chooseFile') return this.chosen(m);
            if (m.action === 'progress' && m.id === this.active) {
                $('Bytes').textContent = this.size(m.bytes) + (m.total > 0 ? ' / '+this.size(m.total) : '');
                return;
            }
            if (m.action === 'response' && m.id === this.active && this.flow?.data && !this.flow.controller)
                return this.completed(m);
            if (m.action === 'load' || m.action === 'store') {
                this.temporary = !!m.temporary;
                if (this.revision !== null && this.revision !== m.revision && m.action === 'load') this.index = -1;
                this.revision = m.revision;
                this.items = m.items || [];
                if (m.action === 'store') {
                    if (!m.error && this.savedIndex !== undefined) {
                        this.index = this.savedIndex;
                        this.name = this.items[this.index]?.name || '';
                        $('Name').textContent = this.name || '新请求';
                    }
                    delete this.savedIndex;
                    if ($('Dialog').open) $('Dialog').close();
                    if (m.error) this.index = -1;
                    this.toast(m.error || (this.temporary ? '集合已更新，仅本窗口有效' : '本地集合已更新'),!!m.error);
                }
                return;
            }
            if (m.action === 'import') this.safely(()=>{
                if (m.error) fail(m.error);
                if (m.text === undefined) return;
                const {items,warnings} = HttpTransfer.importCollection(m.text);
                if (!items.length) fail('未找到可导入的 HTTP 请求');
                const clean = items.map(item=>this.persistent(item));
                this.dialog('导入 Postman 集合');
                $('DialogBody').append(node('strong','将添加 '+items.length+' 条请求到收藏'),
                    node('p','导入后不会自动发送。脚本默认关闭，环境值不导入。'+transferNote,'ht-muted'));
                if (warnings.length) $('DialogBody').append(node('p',warnings.slice(0,5).join(' · '),'ht-muted'));
                this.action('确认导入',()=>this.store([...this.items,...clean]),true);
            });
        }
        render() {
            const busy = !!this.active, r = this.response;
            $('Environment').disabled = busy || !!this.batch;
            for (const key of ['Editor','Tabs','New','Library','History','Save','Curl']) $(key).inert = busy || !!this.batch;
            $('Url').parentElement.inert = busy;
            const passed = this.report.filter(t=>t.type==='pass').length;
            const failed = this.report.filter(t=>t.type==='fail').length;
            $('Report').hidden = busy || !this.report.length;
            $('Report').textContent = passed + failed ? '测试 '+passed+'/'+(passed+failed) : '脚本记录';
            $('Report').classList.toggle('ht-fail',failed>0);
            $('Send').classList.toggle('ht-stop',busy);
            $('Download').disabled = busy;
            setIcon($('Send').firstElementChild,busy ? 'stop' : 'send');
            $('Send').lastElementChild.textContent = busy ? '取消' : '发送';
            $('Send').title = busy ? '取消当前请求' : wtKeys.label('发送请求 · Ctrl + Enter');
            $('Status').textContent = busy ? this.flow.controller ? '执行脚本…' : this.flow.download ? '下载中…' : '请求中…' : !r ? '未发送' :
                r.status ? r.status+' '+(r.reason || '') : '未完成';
            $('Status').dataset.state = busy ? 'busy' : !r ? '' : r.error || r.status>=400 ? 'error' : 'success';
            $('Time').textContent = r ? r.elapsedMs+' ms' : '';
            $('Bytes').textContent = r ? this.size(r.bytes || 0) : '';
            toggle('Views',this.responseView);
            const warn = [r?.error, r?.scriptError, r?.truncated && '预览不完整 · 正文上限 8 MiB，完整文件请使用「下载」重新发送',
                r?.base64 && '二进制响应 · 以 Base64 显示'].filter(Boolean);
            $('Warning').hidden = !warn.length;
            $('Warning').textContent = warn.join(' · ');
            $('Empty').hidden = !!r;
            $('Empty').querySelector('strong').textContent = busy ? this.flow.controller ? '正在执行脚本' : '等待服务器响应' : '等待发送请求';
            $('Empty').querySelector('span').hidden = busy;
            $('File').disabled = !r?.body || !!r.error || !!r.truncated;
            $('Result').hidden = !r;
            let value = r?.body || '';
            if (r && this.responseView === 'tests') {
                const labels = {pass:'✓ 通过',fail:'✗ 失败',skip:'– 跳过',log:'· 输出'};
                value = this.report.map(t=>'['+t.stage+']  '+labels[t.type]+'  '+t.label+(t.error ? '\n    '+t.error : '')).join('\n');
            } else if (r && this.responseView === 'headers') {
                value = (r.headers || []).map(h=>h.key+': '+h.value).join('\n');
            } else if (r && !r.base64 && this.responseView === 'pretty' && value && /^\s*[\[{]/.test(value)) {
                try { value = prettyJson(value); } catch { /* 原文按纯文本展示 */ }
            }
            $('Copy').disabled = $('Find').disabled = !value;
            $('Result').value = value || (r?.downloaded ? '下载完成，文件已保存。' : r && !r.error ? this.responseView === 'headers' ? '没有响应头' : '没有响应正文' : '');
            $('Result').scrollTop = 0;
            $('Result').scrollLeft = 0;
            if (!$('SearchBar').hidden) this.find(0);
        }
        search(show) {
            $('SearchBar').hidden = !show;
            if (show) {
                $('Search').focus();
                $('Search').select();
                this.find(0);
            } else {
                $('Search').value = '';
                $('Result').setSelectionRange(0,0);
            }
        }
        find(step) {
            const area = $('Result'), term = $('Search').value;
            if (!term) { $('Matches').textContent = ''; area.setSelectionRange(0,0); return; }
            const text = area.value;
            let pos = step < 0 ? text.lastIndexOf(term,area.selectionStart-1) :
                text.indexOf(term, step > 0 ? area.selectionEnd : 0);
            if (pos < 0 || (step < 0 && area.selectionStart === 0))
                pos = step < 0 ? text.lastIndexOf(term) : text.indexOf(term);
            $('Matches').textContent = pos < 0 ? '未找到' : '位置 '+(pos+1);
            if (pos < 0) { area.setSelectionRange(0,0); return; }
            area.setSelectionRange(pos,pos+term.length);
            const style = getComputedStyle(area);
            const top = text.slice(0,pos).split('\n').length*parseFloat(style.lineHeight);
            area.scrollTop = Math.max(0,top-area.clientHeight/2);
            if (step) area.focus();
        }
        dialog(title) {
            $('DialogBody').replaceChildren();
            $('DialogButtons').replaceChildren();
            $('DialogError').hidden = true;
            $('DialogTitle').textContent = title;
            if (!$('Dialog').open) $('Dialog').showModal();
        }
        action(text, run, primary = false) {
            const b = button(text,()=>this.safely(run),primary ? 'primary' : '');
            $('DialogButtons').append(b);
            return b;
        }
        store(items,index) {
            if (this.revision === null) fail('收藏仍在加载，请稍后重试');
            if (items.length > 80) fail('最多收藏 80 条请求');
            this.savedIndex = index;
            this.post('store',{items,revision:this.revision});
        }
        save() {
            const draft = this.draft(), initial = this.persistent(draft);
            this.dialog('收藏请求');
            const name = field('请求名称',this.name || initial.method+' '+initial.url.split('?')[0].slice(0,88));
            name.maxLength = 120;
            const label = node('label','名称');
            label.append(name);
            $('DialogBody').append(label,node('p',transferNote,'ht-muted'));
            const commit = update => {
                if (!name.value.trim()) fail('请输入名称');
                const item = this.persistent({...draft,name:name.value.trim()});
                const items = [...this.items], i = update ? this.index : items.length;
                items[i] = item;
                this.store(items,i);
            };
            const update = !!this.items[this.index];
            if (update) this.action('另存一份',()=>commit(false));
            this.action(update ? '更新收藏' : '保存',()=>commit(update),true);
            name.onkeydown = e => { if (e.key==='Enter' && !e.isComposing) this.safely(()=>commit(update)); };
            name.focus();
            name.select();
        }
        library(history) {
            this.dialog(history ? '请求历史' : '请求集合');
            const list = node('div','','ht-list');
            const search = field('筛选请求');
            search.placeholder = '筛选请求名称、方法或地址';
            $('DialogBody').append(search,list,node('p',history ? '只保留本窗口最近 40 条请求，关闭窗口即清空。' :
                '选择请求可载入编辑。'+transferNote,'ht-muted'));
            const render = () => {
                list.replaceChildren();
                const data = history ? this.history : this.items;
                const filter = search.value.trim().toLowerCase();
                data.forEach((item,i)=>{
                    const title = item.name+' '+item.url;
                    if (!(title+' '+item.method).toLowerCase().includes(filter)) return;
                    const row = node('div','','ht-item');
                    const pick = button('',()=>this.load(item,history ? -1 : i),'ht-select');
                    pick.append(node('b',item.method),node('span',history ? item.url : item.name));
                    pick.title = title;
                    row.append(pick);
                    if (history) row.append(node('small',(item.status || '—')+' · '+item.elapsedMs+' ms'));
                    row.append(remove('移除',()=>{
                        if (history) {
                            this.history = this.history.filter(entry=>entry!==item);
                            render();
                        } else {
                            const data = this.items.filter((_,n)=>n!==i);
                            const current = this.index === i ? -1 : this.index > i ? this.index-1 : this.index;
                            this.safely(()=>this.store(data,current));
                        }
                    }));
                    list.append(row);
                });
                if (!list.childElementCount) list.append(node('p',filter ? '没有匹配的请求' :
                    history ? '本窗口尚未发送请求' : '还没有收藏，可从 Postman 导入集合。','ht-muted'));
            };
            search.oninput = render;
            render();
            if (history) {
                this.action('清空历史',()=>{this.history=[];render();}).disabled = !this.history.length;
            } else {
                this.action('批量运行',()=>this.batchSetup()).disabled = !this.items.length && !this.batchReport;
                this.action('导出 Postman 集合',()=>this.post('export',{text:HttpTransfer.exportCollection(this.items)})).disabled = !this.items.length;
                this.action('导入 Postman 集合',()=>this.post('import'),true);
            }
            search.focus();
        }
        batchSetup() {
            this.dialog('批量运行');
            const body = $('DialogBody');
            const check = (title,checked=false) => {
                const label = node('label'), box = field(title,'','checkbox');
                box.checked = checked;
                label.append(box,node('span',title));
                return label;
            };
            const bar = node('div','','ht-row ht-batch-options');
            const count = node('strong');
            const list = node('div','','ht-list ht-batch-list');
            const choices = this.items.map((item,i)=>{
                const row = check(item.name), box = row.firstChild;
                box.disabled = item.parts?.some(p=>p.enabled && p.type==='file') || false;
                box.onchange = ()=>update();
                row.title = item.url;
                row.insertBefore(node('b',item.method),box.nextSibling);
                if (box.disabled) row.append(node('small','需单独选文件'));
                else if (item.preScript || item.testScript) row.append(node('small','脚本'));
                const critical = check('关键');
                critical.title = '本请求失败时停止后续请求和轮次';
                critical.firstChild.setAttribute('aria-label','关键请求 · '+item.name);
                const entry = node('div','','ht-batch-entry');
                entry.append(row,critical);
                list.append(entry);
                return {item,i,box,critical};
            });
            const options = node('div','','ht-row ht-batch-options');
            const stop = check('失败即停',true), scripts = check('启用所选请求的脚本');
            options.append(stop,scripts);
            stop.firstChild.onchange = ()=>update();
            const data = node('details');
            const rows = node('textarea');
            rows.placeholder = '粘贴 JSON 对象数组，每个对象运行一轮。同名变量仅本轮生效。长设备 ID 请用双引号包成字符串。';
            rows.maxLength = 128*1024;
            rows.setAttribute('aria-label','批量运行数据');
            rows.spellcheck = false;
            data.append(node('summary','数据驱动 · 可选'),rows);
            const hint = node('small','关键请求失败时，会停止所有后续步骤和轮次。','ht-muted');
            options.append(hint);
            const update = () => {
                hint.hidden = stop.firstChild.checked;
                const n = choices.filter(c=>c.box.checked).length;
                for (const {box,critical} of choices) {
                    critical.hidden = stop.firstChild.checked || box.disabled;
                    critical.firstChild.disabled = !box.checked;
                }
                count.textContent = '已选 '+n+' / '+choices.length;
                run.disabled = !n;
            };
            const toggleAll = flag => {
                for (const {box} of choices) if (!box.disabled) box.checked = flag;
                update();
            };
            bar.append(count,node('div','','spacer'),button('全选',()=>toggleAll(true),'quiet'),
                button('清空',()=>toggleAll(false),'quiet'));
            body.append(node('p','将在「'+this.environments[this.environment].name+'」依次发送真实请求。请先核对地址与写入操作，只启用可信脚本。','ht-muted'),
                bar,list,options,data);
            this.action('返回集合',()=>this.library(false));
            if (this.batchReport) this.action('上次结果',()=>this.showBatch());
            const run = this.action('开始运行',()=>{
                const selected = choices.filter(c=>c.box.checked);
                if (!selected.length) fail('请选择要运行的请求');
                let table = [{}];
                if (rows.value.trim()) {
                    try { table = JSON.parse(rows.value); }
                    catch { fail('请检查运行数据的 JSON 格式'); }
                }
                if (!Array.isArray(table) || !table.length || table.length>100 || table.length*selected.length>500)
                    fail('请输入 1 至 100 行数据，每次最多发送 500 条请求');
                const queue = [];
                table.forEach((row,index)=>{
                    if (!row || typeof row!=='object' || Array.isArray(row) || Object.keys(row).length>128)
                        fail('第 '+(index+1)+' 行应是最多 128 个字段的对象');
                    const values = new Map();
                    for (const [key,value] of Object.entries(row)) {
                        if (!key.trim() || key!==key.trim() || key.length>128 || !['string','number','boolean'].includes(typeof value))
                            fail('第 '+(index+1)+' 行字段需要有效名称和文本、数字或布尔值');
                        if (typeof value==='number' && (!Number.isFinite(value) ||
                            (Number.isInteger(value) && !Number.isSafeInteger(value))))
                            fail('第 '+(index+1)+' 行字段「'+key+'」的数字超出安全范围，请用双引号包成字符串再运行');
                        values.set(key,String(value));
                    }
                    for (const {item,i,critical} of selected)
                        queue.push({item,i,round:index+1,values,critical:!stop.firstChild.checked && critical.firstChild.checked});
                });
                const variables = Object.fromEntries(this.variables());
                this.checkPlan({items:selected.map(c=>c.item),rows:table,variables},scripts.firstChild.checked,false);
                this.batch = {queue,scripts:scripts.firstChild.checked,stop:stop.firstChild.checked};
                this.batchReport = {total:queue.length,results:[],started:new Date().toISOString()};
                this.showBatch();
                this.nextStep();
            },true);
            update();
        }
        showBatch() {
            this.dialog('集合运行结果');
            $('Dismiss').disabled = !!this.batch;
            const status = this.batchStatus = node('strong');
            status.setAttribute('role','status');
            this.batchList = node('div','','ht-list ht-results');
            $('DialogBody').append(status,this.batchList);
            for (const step of this.batchReport.results) this.showStep(step);
            if (this.batch) {
                this.action('停止运行',()=>this.stopBatch(),true);
            } else {
                const report = this.batchReport;
                const failed = report.results.filter(r=>r.outcome==='failed').length;
                const passed = report.results.filter(r=>r.outcome==='passed').length;
                status.textContent = (report.stopped ? '已停止' : '运行完成')+' · 通过 '+passed+' · 失败 '+failed+
                    ' · 取消或未运行 '+(report.total-passed-failed);
                $('DialogBody').append(node('p','报告只导出序号、轮次、方法、状态、耗时和测试计数，不包含地址、正文或变量。','ht-muted'));
                this.action('返回批量运行',()=>this.batchSetup());
                this.action('导出 JSON 报告',()=>{
                    const results = report.results.map(({name,detail,...stats})=>stats);
                    this.post('exportReport',{text:JSON.stringify({...report,results},null,2)});
                },true);
            }
        }
        showStep(step) {
            const line = node('div','','ht-result-line');
            const title = node('span',step.round+' · '+step.method+' '+step.name);
            const labels = {passed:'通过',failed:'失败',cancelled:'取消'};
            line.dataset.outcome = step.outcome;
            line.append(title,node('b',labels[step.outcome]+'  '+(step.status||'—')),node('small',step.elapsedMs+' ms'));
            if (step.detail) line.append(node('div',step.detail,'ht-detail'));
            this.batchList.append(line);
        }
        nextStep() {
            const batch = this.batch, report = this.batchReport;
            const entry = batch.queue[report.results.length];
            if (batch.cancel || batch.failed || !entry) {
                report.stopped = !!(batch.cancel || batch.failed);
                this.batch = null;
                this.report = [];
                this.response = null;
                this.responseView = 'pretty';
                this.render();
                $('Dismiss').disabled = false;
                if ($('Dialog').open) this.showBatch();
                return;
            }
            const {item,values} = entry;
            this.batchStatus.textContent = '运行中 '+(report.results.length+1)+' / '+report.total+' · '+item.method+' '+item.name;
            // 请求前脚本可改写请求头。每一轮都使用单独草稿，不能修改收藏或当前编辑器。
            try {
                this.startRequest({...item,timeoutMs:item.timeoutMs || 15000},item,this.variables(),batch.scripts,false,new Map(values));
            } catch (e) {
                this.finish({error:e.message,status:0,elapsedMs:0});
            }
        }
        recordStep(message) {
            const batch = this.batch, results = this.batchReport.results;
            const {item,i,round,critical} = batch.queue[results.length];
            const failed = this.report.filter(t=>t.type==='fail');
            const passed = this.report.filter(t=>t.type==='pass');
            const problem = message.error || message.scriptError || (failed.length ? failed[0].label || '测试未通过' : '');
            const ok = !failed.length && !problem && !message.truncated && message.status>=200 && message.status<400;
            const outcome = batch.cancel ? 'cancelled' : ok ? 'passed' : 'failed';
            const detail = batch.cancel ? '运行已停止' : problem || (message.truncated ? '响应被截断' :
                failed.length+passed.length ? '测试通过 '+passed.length+' / '+(failed.length+passed.length) : '');
            const step = {round,index:i+1,method:item.method,name:item.name,outcome,status:message.status || 0,
                elapsedMs:message.elapsedMs || 0,passed:passed.length,failed:failed.length,critical,
                detail:((critical && !ok && !batch.cancel ? '关键请求失败，已停止后续步骤。' : '')+detail).slice(0,320)};
            results.push(step);
            this.showStep(step);
            this.batchList.scrollTop = this.batchList.scrollHeight;
            if ((batch.stop || critical) && !ok) batch.failed = true;
            setTimeout(()=>this.nextStep(),0);
        }
        stopBatch() {
            if (!this.batch || this.batch.cancel) return;
            this.batch.cancel = true;
            this.batchStatus.textContent = '正在停止…';
            if (this.flow?.controller) this.flow.controller.abort();
            else if (this.active) this.post('cancel',{id:this.active});
        }
        curl() {
            this.dialog('cURL');
            const box = node('textarea');
            box.spellcheck = false;
            box.placeholder = '在这里粘贴 cURL 命令，仅解析参数，不执行脚本';
            box.setAttribute('aria-label','cURL 命令');
            $('DialogBody').append(box,node('p','cURL 不含脚本，文件使用占位符。复制时会替换认证和常见敏感字段，允许重定向时省略敏感自定义请求头。','ht-muted'));
            this.action('复制当前请求为 cURL',()=>{
                const text = HttpTransfer.toCurl(this.draft());
                this.post('copy',{text});
                $('Dialog').close();
            }).disabled = !$('Url').value.trim();
            this.action('载入编辑器',()=>{
                const item = HttpTransfer.parseCurl(box.value);
                this.load(item);
                if (item.warnings?.length) this.toast(item.warnings.join(' · '));
            },true);
            box.focus();
        }
        zoom(area) {
            if (area) this.root.dataset.zoom = area;
            else delete this.root.dataset.zoom;
            for (const name of ['Request','Response']) {
                const active = area === name.toLowerCase(), b = $('Zoom'+name);
                b.title = active ? '还原大小' : name === 'Request' ? '放大请求区' : '放大响应区';
                b.setAttribute('aria-label',b.title);
                setIcon(b.firstElementChild,active ? 'collapse' : 'expand');
            }
        }
        layout() {
            const split = $('Split');
            const move = y => {
                const box = this.root.getBoundingClientRect();
                const height = box.height - split.offsetHeight;
                const request = Math.max(238,Math.min(height-135,y-box.top-split.offsetHeight/2));
                this.root.style.setProperty('--http-top',request+'px');
                split.setAttribute('aria-valuenow',Math.round(100*request/height));
            };
            split.onpointerdown = e => {
                if (e.button === 0) split.setPointerCapture(e.pointerId);
            };
            split.onpointermove = e => { if (split.hasPointerCapture(e.pointerId)) move(e.clientY); };
            split.ondblclick = () => {
                this.root.style.removeProperty('--http-top');
                split.setAttribute('aria-valuenow','48');
            };
            split.onkeydown = e => {
                if (!['ArrowUp','ArrowDown'].includes(e.key)) return;
                e.preventDefault();
                move(split.getBoundingClientRect().top+split.offsetHeight/2+(e.key==='ArrowDown'?16:-16));
            };
            for (const name of ['Request','Response']) {
                const area = name.toLowerCase(), zoom = () => this.zoom(this.root.dataset.zoom===area?'':area);
                $('Zoom'+name).onclick = zoom;
                $('Zoom'+name).parentElement.ondblclick = e => {
                    if (!e.target.closest('button,select,input')) zoom();
                };
            }
            document.addEventListener('keydown',e=>{
                if (document.getElementById('panels').dataset.screen!=='http' || e.defaultPrevented || e.isComposing ||
                    e.repeat || document.querySelector('dialog[open]')) return;
                if (e.key==='Escape') {
                    if (!$('SearchBar').hidden) this.search(false);
                    else if (this.root.dataset.zoom) this.zoom('');
                    else return;
                } else if (!wtKeys.pressed(e)) return;
                else if (e.key==='Enter') { if (!this.active) $('Send').click(); }
                else if (e.code==='KeyF') { if (!$('Find').disabled) this.search(true); }
                else if (e.code==='KeyS') $('Save').click();
                else return;
                e.preventDefault();
            });
        }
    };
})();
