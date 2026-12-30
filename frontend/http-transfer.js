// 只在内存中转换请求。输入永远不会交给 shell、脚本引擎或网络接口。
(() => {
    'use strict';
    const methods = new Set(['GET','POST','PUT','DELETE','PATCH','HEAD','OPTIONS']);
    const bodyTypes = new Set(['none','json','text','form','multipart']);
    const fileWarning = '文件仅保留表单字段，发送前请逐项重新选择本机文件';
    const maxParts = 128, maxScript = 32 * 1024;
    // 与 native/transport/http_client.cpp 的保留字段保持一致。
    const managed = new Set(['host','content-length','transfer-encoding','connection','keep-alive',
        'te','trailer','upgrade','proxy-authorization','proxy-authenticate','proxy-connection','expect']);
    function disableManaged(item, fields) {
        for (const header of item.headers) {
            if (!header.enabled || !managed.has(header.key.toLowerCase())) continue;
            header.enabled = false;
            fields.add(header.key.toLowerCase());
        }
    }
    const managedWarning = fields => '以下请求头由网络引擎管理，已自动禁用 ' + [...fields].join('、');
    const schema = 'https://schema.getpostman.com/json/collection/v2.1.0/collection.json';
    const maxItems = 80;
    const variable = /^\{\{[^{}\r\n]{1,128}\}\}$/;
    const str = value => value == null ? '' : String(value);
    const fail = message => { throw new Error(message); };
    const object = value => value && typeof value === 'object' && !Array.isArray(value);
    const media = headers => (headers.find(h => h.enabled && h.key.toLowerCase() === 'content-type')?.value || '')
        .split(';')[0].trim().toLowerCase();
    const jsonMime = mime => mime === 'application/json' || mime.endsWith('+json');
    const formMime = 'application/x-www-form-urlencoded';
    const headerLine = line => {
        const colon = line.indexOf(':');
        if (colon < 1) fail('请求头需使用“名称: 值”格式');
        return {key:line.slice(0, colon).trim(), value:line.slice(colon + 1).trim(), enabled:true};
    };
    function scriptText(value) {
        if (value == null) return '';
        if (typeof value !== 'string') fail('脚本应为 JavaScript 文本');
        if (value.length > maxScript) fail('前置或后置脚本超过 32 Ki 字符限制');
        return value;
    }
    function multipart(list) {
        if (!Array.isArray(list) || list.length > maxParts) fail('multipart 表单最多支持 128 项');
        let size = 0;
        return list.map(part => {
            if (!object(part) || !['text','file'].includes(part.type)) fail('不支持此表单字段类型');
            const key = str(part.key), contentType = str(part.contentType).trim();
            if (!key.trim() || key.length > 256 || /[\x00-\x1f\x7f"\\]/.test(key)) fail('表单字段名称无效');
            if (contentType && (contentType.length > 256 ||
                !/^[\w!#$%&'*+.^|~-]+\/[\w!#$%&'*+.^|~-]+(?:; *charset=[\w.-]+)?$/i.test(contentType)))
                fail('表单字段的媒体类型无效');
            // 只复制白名单字段，文件路径、文件名、临时选择令牌一律留在当前编辑器。
            const value = part.type === 'file' ? '' : str(part.value);
            size += value.length;
            if (size > 1024 * 1024 || value.includes('\0')) fail('表单文字内容过大或含二进制数据');
            const result = {key,value,enabled:part.enabled !== false,type:part.type};
            if (contentType) result.contentType = contentType;
            return result;
        });
    }
    function normalize(source) {
        if (!object(source)) fail('请求格式无效');
        const method = str(source.method || 'GET').trim().toUpperCase();
        if (!methods.has(method)) fail('不支持此请求方法');
        const url = str(source.url).trim();
        if (url.length > 8192 || /[\x00-\x1f\x7f\\]/.test(url) ||
            !/^(?:https?:\/\/[^/?#\s]|\{\{[^{}\r\n]{1,128}\}\})/i.test(url))
            fail('地址须为 HTTP、HTTPS 或变量开头的网址');
        const list = source.headers ?? [];
        if (!Array.isArray(list) || list.length > 128) fail('请求头格式无效或超过 128 项');
        let headers = list.map(h => {
            if (!object(h)) fail('请求头格式无效');
            const key = str(h.key).trim(), value = str(h.value);
            if (!/^[!#$%&'*+.^_\x60|~0-9A-Za-z-]{1,256}$/.test(key) ||
                /[\x00-\x08\x0a-\x1f\x7f]/.test(value) || value.length > 16384)
                fail('请求头名称或内容无效');
            return {key,value,enabled:h.enabled !== false};
        });
        let bodyType = source.bodyType || 'none';
        if (!bodyTypes.has(bodyType)) fail('不支持此请求正文格式');
        const parts = bodyType === 'multipart' ? multipart(source.parts || []) : [];
        if (bodyType === 'multipart') headers = headers.filter(h => h.key.toLowerCase() !== 'content-type');
        const body = bodyType === 'none' || bodyType === 'multipart' ? '' : str(source.body);
        if (bodyType === 'form' && body.split('&',129).length > 128)
            fail('URL 编码表单最多支持 128 行');
        if (body.length > 1024 * 1024 || body.includes('\0')) fail('请求正文过大或含二进制数据');
        if (method === 'GET' || method === 'HEAD') {
            if (body || parts.length) fail('GET 和 HEAD 不支持请求正文');
            bodyType = 'none';
        }
        const a = source.auth || {}, type = a.type || 'none';
        if (!['none','basic','bearer'].includes(type)) fail('不支持此认证方式');
        if (type !== 'none' && headers.some(h => h.enabled && h.key.toLowerCase() === 'authorization'))
            fail('不能同时使用多组认证信息');
        const auth = {type,username:type === 'basic' ? str(a.username) : '',
            password:type === 'basic' ? str(a.password) : '',token:type === 'bearer' ? str(a.token) : ''};
        if ([auth.username,auth.password,auth.token].some(v => v.length > 16384 || /[\0\r\n]/.test(v)))
            fail('认证字段格式无效');
        return {name:str(source.name || method + ' 请求').trim().slice(0,256),method,url,headers,bodyType,body,auth,parts,
            preScript:scriptText(source.preScript),testScript:scriptText(source.testScript),
            followRedirects:source.followRedirects !== false};
    }

    function encode(value, form = false) {
        let result;
        try {
            result = str(value).split(/(\{\{[^{}\r\n]{1,128}\}\})/g)
                .map(part => variable.test(part) ? part : encodeURIComponent(part)).join('');
        }
        catch { fail('字符编码无效'); }
        // 变量在发送前才替换。URL 中已有的转义不能再次编码。
        return form ? result.replace(/%20/g,'+') : result.replace(/%25([a-f\d]{2})/gi,'%$1');
    }
    function decode(value) {
        const text = value.replace(/\+/g,' ');
        try { return decodeURIComponent(text); } catch { return text; }
    }
    function pairs(list, form) {
        if (!Array.isArray(list) || list.length > 4096) fail('参数列表无效或过长');
        return list.filter(p => object(p) && !p.disabled).map(p => {
            const key = encode(p.key,form);
            return p.value == null && !form ? key : key + '=' + encode(p.value,form);
        }).join('&');
    }
    function addQuery(url, query) {
        if (!query) return url;
        const index = url.indexOf('#');
        const base = index < 0 ? url : url.slice(0,index);
        return base + (/[?&]$/.test(base) ? '' : base.includes('?') ? '&' : '?') + query +
            (index < 0 ? '' : url.slice(index));
    }
    function postmanUrl(value) {
        if (typeof value === 'string') return value;
        if (!object(value)) fail('缺少请求地址');
        let raw = str(value.raw);
        if (!raw) {
            const host = Array.isArray(value.host) ? value.host.join('.') : str(value.host);
            const protocol = value.protocol ? str(value.protocol) + '://' : '';
            const path = Array.isArray(value.path) ? value.path.map(p => object(p) ? str(p.value) : str(p)).join('/') : str(value.path);
            raw = protocol + host + (value.port ? ':'+value.port : '') + (path ? '/' + path.replace(/^\//,'') : '');
        }
        // Collection v2.1 将 :id 的值放在 url.variable，不能把占位符原样发给设备。
        // 只展开完整路径段，未赋值和敏感参数交给发送时的环境解析。
        if (value.variable != null && !Array.isArray(value.variable)) fail('路径变量格式无效');
        const variables = new Map();
        for (const v of value.variable || []) {
            if (!v?.key || v.disabled || v.value == null || v.value === '') continue;
            variables.set(str(v.key),safeValue(str(v.value),secretKind(v.key)));
        }
        const path = raw.split(/[?#]/,1)[0];
        raw = path.replace(/\/:([\w.-]{1,128})(?=\/|$)/g, (_,key) =>
            '/' + (variables.has(key) ? encode(variables.get(key)) : '{{'+key+'}}')) + raw.slice(path.length);
        if (value.query?.length) raw = addQuery(raw.split(/[?#]/)[0], pairs(value.query,false));
        return raw;
    }
    function postmanAuth(auth) {
        if (!auth || auth.type === 'noauth') return {type:'none'};
        const type = auth.type;
        if (!['basic','bearer'].includes(type)) fail('不支持此认证方式');
        const values = auth[type];
        if (!Array.isArray(values)) fail('认证字段格式无效');
        const field = key => str(values.find(entry => entry?.key === key)?.value);
        return {type,username:field('username'),password:field('password'),token:field('token')};
    }
    function fromPostman(request, name, inherited) {
        if (typeof request === 'string') return normalize({name,url:request,auth:postmanAuth(inherited)});
        if (!object(request)) fail('缺少请求定义');
        const h = request.header || [];
        if (!Array.isArray(h) && typeof h !== 'string') fail('请求头格式无效');
        const headers = Array.isArray(h) ? h.map(entry => ({
            key:str(entry?.key),value:str(entry?.value),enabled:!entry?.disabled
        })) : h.split(/\r?\n/).filter(Boolean).map(headerLine);
        const payload = request.body;
        let bodyType = 'none', body = '';
        const parts = [];
        if (payload && !payload.disabled && payload.mode) {
            if (payload.mode === 'raw') {
                if (typeof payload.raw !== 'string') fail('原始正文不是文本');
                body = payload.raw;
                const mime = media(headers);
                bodyType = payload.options?.raw?.language === 'json' || jsonMime(mime) ? 'json' :
                    mime === formMime ? 'form' : 'text';
            } else if (payload.mode === 'urlencoded') {
                bodyType = 'form';
                body = pairs(payload.urlencoded,true);
            } else if (payload.mode === 'formdata') {
                bodyType = 'multipart';
                if (!Array.isArray(payload.formdata)) fail('multipart 字段格式无效');
                for (const field of payload.formdata) {
                    if (!object(field)) fail('表单字段无效');
                    const type = field.type || (field.src != null ? 'file' : 'text');
                    const count = type === 'file' && Array.isArray(field.src) ? Math.max(1,field.src.length) : 1;
                    if (count + parts.length > maxParts) fail('multipart 表单最多支持 128 项');
                    for (let i = 0; i < count; i++)
                        parts.push({type,key:field.key,enabled:!field.disabled,contentType:field.contentType,
                            value:type === 'file' ? '' : field.value});
                }
            } else fail('不支持此请求正文格式');
        }
        const auth = request.auth?.type === 'inherit' ? inherited : request.auth || inherited;
        return normalize({name,method:request.method,url:postmanUrl(request.url),headers,bodyType,body,parts,auth:postmanAuth(auth)});
    }
    function importCollection(text, strict = false) {
        if (typeof text !== 'string' || text.length > 4 * 1024 * 1024) fail('集合为空或超过大小限制');
        let collection;
        try { collection = JSON.parse(text.replace(/^\uFEFF/,'')); }
        catch { fail('无法读取集合，请检查 JSON 格式'); }
        if (!Array.isArray(collection?.item) || (collection.info?.schema &&
            !/\/v2\.1(?:\.0)?\/collection\.json$/i.test(collection.info.schema)))
            fail('请选择 Postman Collection v2.1 文件');
        const items = [], warnings = [], disabled = new Set();
        let count = 0, skipped = 0, truncated = false, external = false, disabledScripts = false;
        // 保留集合、文件夹、请求的执行顺序。多个脚本共享 pm，各自拥有独立的声明和 return。
        function combine(sources) {
            if (!sources?.length) return '';
            if (sources.length === 1) return sources[0];
            return scriptText(sources.map(code => 'await (async () => {\n' + code + '\n})();').join('\n'));
        }
        function scriptsFor(node, parent) {
            if (!node?.event) return parent;
            if (!Array.isArray(node.event)) fail('脚本事件格式无效');
            const result = {preScript:[...(parent.preScript || [])],testScript:[...(parent.testScript || [])]};
            for (const event of node.event) {
                const key = event?.listen === 'prerequest' ? 'preScript' : event?.listen === 'test' ? 'testScript' : '';
                if (!key) continue;
                const script = event.script;
                if (event.disabled === true || script?.disabled === true) {
                    disabledScripts = true;
                    continue;
                }
                if (script?.src || (script?.type && !/^(?:(?:application|text)\/)?javascript$/i.test(script.type))) {
                    external = true;
                    continue;
                }
                const exec = typeof script === 'string' ? script : script?.exec;
                if (Array.isArray(exec) && exec.some(line => typeof line !== 'string')) fail('脚本行格式无效');
                const code = scriptText(Array.isArray(exec) ? exec.join('\n') : exec);
                if (code) result[key].push(code);
            }
            return result;
        }
        function visit(folder, path, auth, depth, follow = true, inherited = {}) {
            if (depth > 16) fail('集合目录嵌套过深');
            const scripts = scriptsFor(folder,inherited);
            if (folder.auth && folder.auth.type !== 'inherit') auth = folder.auth;
            if (typeof folder.protocolProfileBehavior?.followRedirects === 'boolean')
                follow = folder.protocolProfileBehavior.followRedirects;
            for (const entry of folder.item) {
                if (truncated) return;
                if (items.length >= maxItems || ++count > 4000) { truncated = true; return; }
                const name = (path + str(entry?.name || '未命名请求')).slice(0,256);
                try {
                    if (Array.isArray(entry?.item)) { visit(entry,name + ' / ',auth,depth+1,follow,scripts); continue; }
                    const item = fromPostman(entry?.request,name,auth);
                    const stages = scriptsFor(entry.request,scriptsFor(entry,scripts));
                    item.preScript = combine(stages.preScript);
                    item.testScript = combine(stages.testScript);
                    const redirects = entry.protocolProfileBehavior?.followRedirects;
                    item.followRedirects = typeof redirects === 'boolean' ? redirects : follow;
                    disableManaged(item,disabled);
                    items.push(item);
                }
                catch (e) {
                    if (++skipped <= 10) warnings.push('已跳过第 ' + count + ' 项，' + e.message);
                }
            }
        }
        visit(collection,'',null,0);
        if (strict && (skipped || truncated || external))
            fail(warnings[0] || (truncated ? '集合超过 80 项或目录过大' : '集合包含不支持的外部脚本'));
        if (disabled.size) warnings.unshift(managedWarning(disabled));
        if (skipped > 10) warnings.push('共跳过 ' + skipped + ' 项无效或不支持的请求');
        if (items.some(item => item.parts.some(part => part.type === 'file'))) warnings.unshift(fileWarning);
        if (external) warnings.unshift('已忽略外部或非 JavaScript 脚本');
        if (disabledScripts) warnings.unshift('已跳过集合中禁用的脚本');
        if (items.some(item => item.preScript || item.testScript))
            warnings.unshift('已保留脚本原文，默认关闭。脚本中可能含密钥等敏感信息，请复核后再启用、收藏或导出');
        if (truncated) warnings.push('已达到导入上限，每次最多导入 80 个请求');
        return {items,warnings};
    }

    // 有意只识别一条 cURL 命令。单引号内是字面量，不解释环境变量、重定向或文件。
    function words(text) {
        if (typeof text !== 'string' || text.length > 2 * 1024 * 1024 || text.includes('\0'))
            fail('cURL 内容无效或过长');
        const result = [];
        let word = '', quote = '', started = false;
        function flush() {
            if (started) result.push(word);
            if (result.length > 2048) fail('cURL 参数过多');
            word = ''; started = false;
        }
        text = text.trim().replace(/\r\n/g,'\n');
        for (let i=0; i<text.length; i++) {
            const c = text[i], next = text[i+1];
            if (quote === "'") {
                if (c === "'") quote = ''; else word += c;
                continue;
            }
            if (c === '\\' || (!quote && c === '^' && next === '\n')) {
                if (!next) fail('cURL 转义不完整');
                if (next === '\n') { i++; continue; }
                if (quote && !['"','\\','$','\x60'].includes(next)) word += c;
                else word += text[++i];
                started = true; continue;
            }
            if (c === '\x60' || (c === '$' && next && /[({\w'"]/.test(next)))
                fail('不支持命令替换或 shell 变量，请改用 {{变量}}');
            if (quote) {
                if (c === quote) quote = ''; else word += c;
                continue;
            }
            if (/[\r\n|;&<>()]/.test(c)) fail('仅支持单条 cURL 命令，地址和正文请加引号');
            if (/\s/.test(c)) { flush(); continue; }
            if (c === '"' || c === "'") quote = c;
            else word += c;
            started = true;
        }
        if (quote) fail('cURL 引号未闭合');
        flush();
        if (!/^curl(?:\.exe)?$/i.test(result.shift() || '')) fail('请输入以 curl 开头的命令');
        return result;
    }
    function curlPart(input,literal) {
        const equal = input.indexOf('=');
        if (equal < 1) fail('请使用 -F 名称=内容 指定表单字段');
        const key = input.slice(0,equal), raw = input.slice(equal+1);
        if (literal) return {key,type:'text',value:raw};
        const file = raw.startsWith('@');
        if (raw.startsWith('<')) fail('不支持读取文件内容作为文本，请直接粘贴文字');
        const data = file ? raw.slice(1) : raw;
        const token = /^(?:"((?:\\.|[^"\\])*)"|([^";][^;]*|))(?:;([\s\S]*))?$/.exec(data);
        if (!token) fail('multipart 表单引号或参数无效');
        const [,quoted,plain,options] = token;
        if (file && (!quoted && !plain || plain?.includes(','))) fail('请为每个文件分别指定一个 -F 参数');
        const part = {key,type:file ? 'file' : 'text',value:file ? '' : quoted?.replace(/\\(["\\])/g,'$1') ?? plain};
        if (options) {
            for (const option of options.split(';')) {
                if (/^type=/i.test(option)) part.contentType = option.slice(5);
                else if (/^ *charset=/i.test(option) && part.contentType) part.contentType += ';' + option;
                else if (!file || !/^filename=/i.test(option)) fail('不支持此 multipart 字段选项');
            }
        }
        return part;
    }
    function parseCurl(text) {
        const args = words(text), headers = [], payloads = [], parts = [];
        let method = '', url = '', auth = {type:'none'}, head = false, get = false, json = false, form = false;
        let followRedirects = false;
        const setUrl = value => {
            if (url || !value) fail('每次只能导入一个请求地址');
            url = value;
        };
        const setAuth = value => {
            if (auth.type !== 'none') fail('不能同时使用多组认证信息');
            auth = value;
        };
        for (let i=0; i<args.length; i++) {
            const arg = args[i];
            const attached = /^(--[\w-]+)=([\s\S]*)$/.exec(arg) || /^(-[XHduF])([\s\S]+)$/.exec(arg);
            const flag = attached ? attached[1] : arg;
            const value = () => {
                if (attached) return attached[2];
                if (++i >= args.length) fail('cURL 参数缺少值');
                return args[i];
            };
            if (!flag.startsWith('-')) setUrl(flag);
            else if (flag === '--url') setUrl(value());
            else if (flag === '-X' || flag === '--request') {
                method = value().toUpperCase();
                if (!methods.has(method)) fail('不支持此请求方法');
            } else if (flag === '-H' || flag === '--header') {
                const line = value();
                if (line.startsWith('@')) fail('不支持从文件读取请求头');
                const h = headerLine(line);
                const bearer = h.key.toLowerCase() === 'authorization' && /^Bearer\s+(.+)$/i.exec(h.value);
                if (bearer) setAuth({type:'bearer',token:bearer[1]});
                else headers.push(h);
            } else if (flag === '-u' || flag === '--user') {
                const credentials = value(), colon = credentials.indexOf(':');
                if (colon < 0) fail('Basic 认证需要用户名和密码');
                setAuth({type:'basic',username:credentials.slice(0,colon),password:credentials.slice(colon+1)});
            } else if (flag === '--oauth2-bearer') setAuth({type:'bearer',token:value()});
            else if (flag === '-F' || flag === '--form' || flag === '--form-string')
                parts.push(curlPart(value(),flag === '--form-string'));
            else if (['-d','--data','--data-raw','--data-binary','--data-urlencode','--json'].includes(flag)) {
                let data = value();
                if (data.startsWith('@') && flag !== '--data-raw') fail('不支持从文件读取正文');
                if (flag === '--data-urlencode') {
                    form = true;
                    const split = data.indexOf('=');
                    if (split < 0 && data.includes('@')) fail('不支持从文件读取表单');
                    data = (split > 0 ? data.slice(0,split+1) : '') + encode(data.slice(split+1),true);
                }
                if (flag === '--json') json = true;
                payloads.push(data);
            } else if (attached) fail('不支持此 cURL 参数');
            else if (flag === '-G' || flag === '--get') get = true;
            else if (flag === '-I' || flag === '--head') head = true;
            else if (flag === '--location') followRedirects = true;
            else if (flag === '--no-location') followRedirects = false;
            else if (/^-[gLsS]+$/.test(flag)) followRedirects ||= flag.includes('L');
            else if (!['--globoff','--basic','--compressed','--silent','--show-error'].includes(flag))
                fail('含不支持的 cURL 参数，请仅保留地址、方法、请求头、认证及正文');
        }
        if (parts.length && (get || head || payloads.length)) fail('multipart 与其他正文或 GET、HEAD 选项冲突');
        if ((head && !get && payloads.length) || (json && get)) fail('cURL 方法与正文参数冲突');
        const body = payloads.join('&');
        if (get) url = addQuery(url,body);
        method = method || (head ? 'HEAD' : (payloads.length || parts.length) && !get ? 'POST' : 'GET');
        if (json) {
            for (const key of ['Content-Type','Accept'])
                if (!headers.some(h => h.key.toLowerCase() === key.toLowerCase()))
                    headers.push({key,value:'application/json',enabled:true});
        }
        const mime = media(headers);
        const bodyType = parts.length ? 'multipart' : get || !payloads.length ? 'none' :
            json || jsonMime(mime) || (!mime && /^\s*[\[{]/.test(body)) ? 'json' :
            mime === formMime || form || (!mime && body.includes('=')) ? 'form' : 'text';
        const item = normalize({name:'cURL 请求',method,url,headers,bodyType,body,parts,auth,followRedirects});
        const disabled = new Set();
        disableManaged(item,disabled);
        const warnings = [];
        if (disabled.size) warnings.push(managedWarning(disabled));
        if (parts.some(part => part.type === 'file')) warnings.push(fileWarning);
        if (warnings.length) item.warnings = warnings;
        return item;
    }

    // 只在导出、复制和持久化时使用。认证状态不引用原对象，变量只保留名称。
    function secretKind(key) {
        const name = decode(key).replace(/([a-z\d])([A-Z])/g,'$1-$2').toLowerCase();
        if (/密码|口令|密钥|令牌|凭证|签名|会话|授权/.test(name)) return 'secret';
        const fields = name.split(/[^a-z0-9]+/);
        const compact = fields.join('');
        if (/(?:password|passwd|passcode|passphrase)$/.test(compact) || fields.some(x => /^(?:pass|pwd|pin|password)$/.test(x))) return 'password';
        if (/username$/.test(compact)) return 'username';
        if (/cookie/.test(compact)) return 'cookie';
        if (/token|bearer|jwt/.test(compact)) return 'token';
        if (/(?:auth$|authorization|apikey|accesskey|privatekey|appkey|secret|session|signature|credential|password|csrf|xsrf|subscriptionkey)/.test(compact) ||
            fields.some(x => /^(?:key|sign|sig|nonce|ak|sk|auth|pwd|secret|psk|hmac|otp)$/.test(x))) return 'secret';
        return '';
    }
    const masked = (value,kind) => !value || variable.test(value) ? value : '{{' + kind + '}}';
    function safeValue(value, kind = '') {
        if (!value || variable.test(value)) return value;
        if (kind) {
            const auth = /^(Bearer|Basic)\s+(.+)$/i.exec(value);
            return auth ? auth[1] + ' ' + masked(auth[2],auth[1].toLowerCase() === 'basic' ? 'basic' : 'token') :
                masked(value,kind);
        }
        const text = decode(value);
        if (/(?:^|[\s:"'])(?:Bearer|Basic)\s+\S|-----BEGIN [\w ]*PRIVATE KEY-----|https?:\/\/[^/?#\s]*@/i.test(text) ||
            /(?:\beyJ[\w-]{6,}\.[\w-]+\.[\w-]+|\b(?:gh[pousr]_|github_pat_|sk[-_]|AKIA|xox[baprs]-)[A-Za-z0-9_-]{8,})/.test(text) ||
            /(?:password|passwd|pwd|token|auth(?:orization)?|bearer|cookie|secret|session|api[-_]?key|private[-_]?key|signature|\bkey|密码|秘钥|密钥|令牌)["'\s]*[:=>]/i.test(text))
            return '{{secret}}';
        return value;
    }
    function safePairs(input) {
        return input.split('&').map(pair => {
            const i = pair.indexOf('=');
            if (i < 0) return safeValue(pair);
            const key = pair.slice(0,i), raw = pair.slice(i+1), kind = secretKind(key);
            if (variable.test(decode(raw))) return pair;
            return key + '=' + safeValue(raw,kind);
        }).join('&');
    }
    function safeUrl(input) {
        const [base, ...query] = input.split('#')[0].split('?');
        const path = base.replace(/^((?:https?:|\{\{[^{}]+\}\}:)\/\/)[^/]*@/i,'$1');
        const parts = path.split('/');
        for (let i=1; i<parts.length; i++) {
            if (!parts[i]) continue;
            const previous = decode(parts[i-1]);
            const kind = i > 1 && /^(?:token|apikey|api-key|secret|password|webhooks?)$/i.test(previous) ? 'secret' : '';
            parts[i] = safeValue(parts[i],kind);
        }
        return parts.join('/') + (query.length ? '?' + safePairs(query.join('?')) : '');
    }
    function safeBody(body, type) {
        if (!body || variable.test(body)) return body;
        if (type === 'form') return safePairs(body);
        if (type !== 'json' && !/^\s*[\[{]/.test(body)) return safeValue(body);
        // 先校验 JSON 结构，再只改写敏感值。设备的长整型 ID、重复字段和未加引号的
        // {{数值变量}} 都不能经过 JSON.parse / stringify 回写，否则会丢失信息。
        const tokens = /("(?:\\.|[^"\\])*")(\s*:)?|\{\{[^{}\r\n]{1,128}\}\}|[{}\[\],]|[^\s:{}\[\],"]+/g;
        try {
            JSON.parse(body.includes('{{') ? body.replace(tokens,t => variable.test(t) ? 'null' : t) : body);
        } catch { return '{{body}}'; }
        const scopes = [];
        let field = '';
        return body.replace(tokens,(part,quoted,colon) => {
            if (colon) { field = secretKind(JSON.parse(quoted)); return part; }
            if (part === ',') return part;
            if (part === '}' || part === ']') { scopes.pop(); return part; }
            const kind = field || scopes[scopes.length-1];
            field = '';
            if (part === '{' || part === '[') { scopes.push(kind); return part; }
            if (variable.test(part)) return part;
            if (!quoted) return kind ? JSON.stringify('{{' + kind + '}}') : part;
            const value = JSON.parse(quoted), clean = safeValue(value,kind);
            return clean === value ? part : JSON.stringify(clean);
        });
    }
    function sanitize(source) {
        const item = normalize(source);
        item.url = safeUrl(item.url);
        item.name = safeValue(item.name);
        for (const h of item.headers) h.value = safeValue(h.value,secretKind(h.key));
        for (const key of ['username','password','token']) item.auth[key] = masked(item.auth[key],key);
        for (const part of item.parts) {
            if (part.type === 'file') continue;
            const kind = secretKind(part.key);
            part.value = kind ? safeValue(part.value,kind) : safeBody(part.value,'text');
        }
        item.body = safeBody(item.body,item.bodyType);
        return item;
    }

    function exportCollection(items) {
        if (!Array.isArray(items) || items.length > maxItems) fail('一次最多导出 80 个请求');
        const item = items.map(source => {
            const {name,method,url,headers,bodyType,body,parts,preScript,testScript,auth,followRedirects} = sanitize(source);
            const header = headers.map(({key,value,enabled}) => ({key,value,type:'text',disabled:!enabled}));
            const request = {method,url,header,auth:{type:'noauth'}};
            if (auth.type !== 'none') {
                const keys = auth.type === 'basic' ? ['username','password'] : ['token'];
                request.auth = {type:auth.type,[auth.type]:keys.map(key => ({key,value:auth[key],type:'string'}))};
            }
            if (bodyType === 'form') {
                request.body = {mode:'urlencoded',urlencoded:body ? body.split('&').map(str => {
                    const i = str.indexOf('=');
                    return {key:decode(i < 0 ? str : str.slice(0,i)),value:i < 0 ? '' : decode(str.slice(i+1)),type:'text'};
                }) : []};
            } else if (bodyType === 'multipart') {
                request.body = {mode:'formdata',formdata:parts.map(part => {
                    const row = {key:part.key,type:part.type,disabled:!part.enabled};
                    if (part.contentType) row.contentType = part.contentType;
                    if (part.type === 'file') {
                        row.src = null;
                        row.description = '请重新选择本机文件';
                    } else row.value = part.value;
                    return row;
                })};
            } else if (bodyType !== 'none') {
                request.body = {mode:'raw',raw:body,options:{raw:{language:bodyType}}};
            }
            const entry = {name,request,protocolProfileBehavior:{followRedirects}};
            const event = [];
            for (const [listen,code] of [['prerequest',preScript],['test',testScript]]) {
                if (code) event.push({listen,disabled:true,script:{type:'text/javascript',exec:code.split('\n')}});
            }
            if (event.length) entry.event = event;
            return entry;
        });
        return JSON.stringify({info:{name:'WaveTrace',schema},item},null,2);
    }
    const quote = text => "'" + text.replace(/'/g,"'\\''") + "'";
    function toCurl(source) {
        const {method,url,headers,bodyType,body,parts,auth,followRedirects} = sanitize(source);
        const args = ['curl','--globoff'];
        if (followRedirects) args.push('-L');
        if (method === 'HEAD') args.push('--head');
        else if (method !== 'POST' || bodyType === 'none') args.push('-X',method);
        args.push('--url',quote(url));
        if (auth.type === 'basic') args.push('-u',quote(auth.username + ':' + auth.password));
        else if (auth.type === 'bearer') args.push('-H',quote('Authorization: Bearer ' + auth.token));
        for (const h of headers) {
            const key = h.key.toLowerCase();
            if (!h.enabled || managed.has(key)) continue;
            // cURL -L 会把普通自定义头带到下一站。避免用户填写占位符后跨站转发密钥。
            if (followRedirects && key !== 'authorization' && (secretKind(h.key) ||
                [...h.value.matchAll(/\{\{([^{}]+)\}\}/g)].some(m => secretKind(m[1])))) continue;
            args.push('-H',quote(h.key + ': ' + h.value));
        }
        if (bodyType === 'multipart') {
            if (!parts.some(p => p.enabled)) fail('请先添加或启用表单字段');
            for (const part of parts) {
                if (!part.enabled) continue;
                if (part.key.includes('=')) fail('cURL 表单字段名不能包含等号');
                const field = part.key + '=';
                if (part.type === 'text' && !part.contentType) {
                    // --form-string 将开头的 @、< 和分号等视为文字。
                    args.push('--form-string',quote(field + part.value));
                    continue;
                }
                const content = part.type === 'file' ? '@{{SELECT_FILE}}' : '"' + part.value.replace(/["\\]/g,'\\$&') + '"';
                args.push('-F',quote(field + content + (part.contentType ? ';type=' + part.contentType : '')));
            }
        } else if (bodyType !== 'none') {
            const mime = {json:'application/json',form:formMime,text:'text/plain; charset=utf-8'}[bodyType];
            if (!media(headers)) args.push('-H',quote('Content-Type: ' + mime));
            args.push('--data-raw',quote(body));
        }
        return args.join(' ');
    }
    // 批处理不接受会在编辑器中被容错转换为空正文或 "[object Object]" 的字段。
    function collectionItem(source) {
        if (!object(source) || typeof source.url !== 'string' ||
            (source.method !== undefined && (typeof source.method !== 'string' || !source.method.trim())))
            fail('请求地址或方法格式无效');
        const kind = source.bodyType === undefined ? 'none' : source.bodyType;
        if (!bodyTypes.has(kind)) fail('不支持此请求正文格式');
        if (kind === 'none' || kind === 'multipart') {
            if (source.body !== undefined && source.body !== '') fail('有正文时请指定正确的 bodyType');
        } else if (typeof source.body !== 'string') fail('请求正文须为文本');
        if (source.auth !== undefined && (!object(source.auth) ||
            ['type','username','password','token'].some(k=>source.auth[k]!==undefined && typeof source.auth[k]!=='string')))
            fail('认证信息格式无效');
        for (const key of ['critical','followRedirects'])
            if (source[key] !== undefined && typeof source[key] !== 'boolean') fail(key+' 应为布尔值');
        if (source.timeoutMs !== undefined &&
            (!Number.isInteger(source.timeoutMs) || source.timeoutMs<100 || source.timeoutMs>120000))
            fail('超时须为 100 到 120000 毫秒');
        for (const key of ['headers','parts']) {
            if (source[key]===undefined) continue;
            if (!Array.isArray(source[key]) || source[key].some(entry=>!object(entry) ||
                typeof entry.key!=='string' || (entry.enabled!==undefined && typeof entry.enabled!=='boolean') ||
                ((key==='headers' || entry.type==='text') && typeof entry.value!=='string')))
                fail(key+' 字段格式无效');
        }
        if (kind!=='multipart' && source.parts?.length) fail('附件需要 multipart 正文');
        const item = normalize(source);
        if (source.critical) item.critical = true;
        if (source.timeoutMs!==undefined) item.timeoutMs = source.timeoutMs;
        item.parts.forEach((part,j)=>{
            const original = source.parts[j];
            if (['fileId','filePath','path','src'].some(k=>k in original)) fail('附件只支持内联数据，不能使用本地路径或文件标识');
            if (part.type!=='file' || !part.enabled) return;
            const {fileName,dataBase64} = original;
            if (typeof fileName!=='string' || !fileName || typeof dataBase64!=='string')
                fail('文件字段需要内联 fileName 和 dataBase64');
            Object.assign(part,{fileName,dataBase64});
        });
        return item;
    }
    // 两端的批处理都要检查逐行展开后的值。原生预检收到的是未展开的模板，
    // 不能据此判断认证、报头和表单字段最终是否合法。错误信息不回显变量内容。
    function validateResolved({url,headers,auth,parts,bodyType,body}) {
        const encoder = new TextEncoder();
        const bytes = s=>encoder.encode(s).length;
        const unsafe = /[\x00-\x1f\x7f-\x9f\u2028\u2029\ud800-\udfff]/u;
        let parsed;
        try { parsed = new URL(url); } catch { fail('请求网址格式无效'); }
        if (!['http:','https:'].includes(parsed.protocol) || parsed.username || parsed.password ||
            parsed.port==='0' || unsafe.test(url) || bytes(url)>8192 || parsed.href.length>8192 ||
            /%(?:[01][0-9a-f]|7f)/i.test(parsed.href)) fail('请检查 HTTP 地址和认证信息');
        let size = 0, count = headers.length;
        for (const {key,value} of headers) {
            if (unsafe.test(value)) fail('请求头内容含控制字符');
            size += key.length + bytes(value) + 4;
        }
        if (auth.type==='basic') {
            const {username,password=''} = auth;
            if (!username || username.includes(':') || unsafe.test(username) || unsafe.test(password))
                fail('Basic 认证需要有效用户名，用户名不能含冒号');
            size += 17 + 6 + 4*Math.ceil(bytes(username+':'+password)/3);
            ++count;
        } else if (auth.type==='bearer') {
            if (!auth.token || auth.token.includes(' ') || unsafe.test(auth.token)) fail('Bearer 认证需要有效令牌');
            size += 17 + 7 + bytes(auth.token);
            ++count;
        }
        // 与 HttpClient::parseContent 一样计入自动添加的 Authorization 和 Content-Type。
        if (bodyType!=='none' && !headers.some(h=>h.key.toLowerCase()==='content-type')) {
            const lengths = {json:'application/json'.length,form:formMime.length,text:'text/plain; charset=utf-8'.length,
                multipart:'multipart/form-data; boundary=WaveTrace-'.length+32};
            size += 16 + lengths[bodyType];
            ++count;
        }
        if (size>65536 || count>128) fail('含认证的请求头不能超过 128 项或 64 KiB');
        if (bytes(body)>1024*1024) fail('请求正文不能超过 1 MiB');
        for (const part of parts) {
            if (!part.key.trim() || bytes(part.key)>256 || unsafe.test(part.key) || /["\\]/.test(part.key))
                fail('表单字段名格式无效或超过 256 字节');
            if (part.type==='text' && part.value.includes('\0')) fail('表单文本不能含空字符');
        }
    }
    // 命令行在第一条网络请求之前验证整批输入，不允许静默跳过断言或省略已有文件。
    function planCollection(spec) {
        const checked = (vars,label) => {
            if (!object(vars) || Object.keys(vars).length > 128) fail(label+'需要不超过 128 项的对象');
            const result = Object.create(null);
            for (const [key,value] of Object.entries(vars)) {
                if (!key || key.trim() !== key || key.length>128 || !['string','boolean','number'].includes(typeof value))
                    fail(label+'含无效的名称或变量类型');
                if (typeof value==='number' && (!Number.isFinite(value) ||
                    (Number.isInteger(value) && !Number.isSafeInteger(value))))
                    fail(label+'的「'+key+'」超出安全范围，长编号请用字符串');
                result[key] = String(value);
            }
            return result;
        };
        if (!object(spec)) fail('需要集合对象');
        if (['item','collection','items'].filter(key=>Object.hasOwn(spec,key)).length!==1)
            fail('请指定且仅指定一种集合');
        const postman = spec.item ? spec : spec.collection;
        const globals = Object.create(null);
        let items;
        if (postman) {
            items = importCollection(JSON.stringify(postman),true).items;
            for (const v of postman.variable ?? []) {
                if (v?.disabled) continue;
                if (typeof v?.key !== 'string') fail('Postman 变量缺少名称');
                globals[v.key] = v.value;
            }
        } else {
            if (!Array.isArray(spec.items)) fail('集合应包含 items 请求数组或 Postman v2.1 的 item 数组');
            if (spec.items.length>maxItems) fail('每批最多 80 个请求');
            items = spec.items.map((source,i)=>{
                try { return collectionItem(source); }
                catch (e) { fail('第 '+(i+1)+' 个请求 · '+e.message); }
            });
        }
        if (items.some(item=>item.parts.some(p=>p.enabled && p.type==='file' && !p.fileName)))
            fail('请使用 WaveTrace 请求数组并提供内联文件，不能读取 Postman 本地文件路径');
        const rows = spec.rows === undefined ? [{}] : spec.rows;
        if (!Array.isArray(rows) || !rows.length || rows.length>100 || !items.length || items.length>80 ||
            rows.length*items.length>500) fail('需要 1 至 80 条请求、1 至 100 轮，合计不超过 500 次');
        if (spec.stopOnFailure!==undefined && typeof spec.stopOnFailure!=='boolean')
            fail('stopOnFailure 应为布尔值');
        const variables = checked({...globals,...checked(spec.variables===undefined?{}:spec.variables,'variables')},'集合变量');
        return {items,variables,rows:rows.map((v,i)=>checked(v,'第 '+(i+1)+' 行')),stopOnFailure:spec.stopOnFailure!==false};
    }
    window.HttpTransfer = Object.freeze({importCollection,exportCollection,planCollection,validateResolved,parseCurl,toCurl,sanitize});
})();
