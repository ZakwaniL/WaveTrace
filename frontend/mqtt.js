// 消息来自原生 MQTT 连接。此视图只保留有界预览，订阅状态以原生回执为准。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const make = (tag, text, className) => {
        const e = document.createElement(tag);
        if (className) e.className = className;
        e.textContent = text;
        return e;
    };
    const labels = {idle:'未连接', pending:'订阅中', subscribed:'已订阅', unsubscribing:'取消中', error:'订阅失败'};
    const utf8 = new TextDecoder('utf-8', {ignoreBOM:true});
    const encoder = new TextEncoder();
    const validTopic = topic => !!topic && !/[+#\0]/.test(topic) && encoder.encode(topic).length <= 65535;
    function payloadInfo(format, input) {
        const raw = format === 'hex' ? input.replace(/0x/gi,'').replace(/[\s,，]/g,'') : '';
        const count = format === 'hex' ? raw.length / 2 : encoder.encode(input).length;
        let error = '';
        if (format === 'hex' && (/[^a-f0-9]/i.test(raw) || count % 1)) error = 'HEX 字节不完整';
        if (format === 'json' && input) {
            try { JSON.parse(input); } catch { error = 'JSON 格式无效'; }
        }
        if (count > 32768 || (format === 'hex' && input.length > 163840)) error = '超过发送上限';
        return {count,error};
    }
    const hex = data => Array.from(data, b => b.toString(16).padStart(2,'0')).join(' ').toUpperCase();
    function matches(topic, filter) {
        if (!filter) return true;
        const parts = filter.split('/');
        if (parts[0] === '$share') parts.splice(0,2);
        if (topic.startsWith('$') && ['#','+'].includes(parts[0])) return false;
        const levels = topic.split('/');
        for (let i = 0; i < parts.length; i++) {
            if (parts[i] === '#') return true;
            if (i >= levels.length || (parts[i] !== '+' && levels[i] !== parts[i])) return false;
        }
        return levels.length === parts.length;
    }

    // 本机服务独立运行，切换到客户端后保留日志和已连接设备。
    class BrokerView {
        constructor(post, client) {
            this.client = client;
            this.send = (action, args) => post('mqttBroker', {action,...args});
            this.data = {status:'stopped',events:[],clients:[]};
            this.visible = this.peers = false;
            this.follow = true;
            $('mqClientMode').onclick = () => this.show(false);
            $('mqServerMode').onclick = () => this.show(true);
            $('mqRefreshIP').onclick = () => this.send('refresh');
            $('mqListen').onchange = () => {
                $('mqAuth').checked = $('mqListen').value !== '127.0.0.1';
                this.controls();
            };
            $('mqListenPort').oninput = $('mqAuth').onchange = () => this.controls();
            $('mqServerForm').onsubmit = e => {
                e.preventDefault();
                if ($('mqRun').disabled) return;
                if (this.data.status === 'running') return this.send('stop');
                const auth = $('mqAuth').checked;
                const username = auth ? $('mqLogin').value.trim() : '';
                if (auth && (!username || /^#|[:\x00-\x1f\x7f]/.test(username) ||
                    new TextEncoder().encode(username).length > 128)) {
                    $('mqLogin').focus();
                    return client.toast('用户名不能以 # 开头、包含冒号或超过 128 字节',true);
                }
                const password = auth ? $('mqSecret').value : '';
                $('mqSecret').value = '';
                this.send('start',{host:$('mqListen').value,port:Number($('mqListenPort').value),auth,username,password});
            };
            $('mqCopyURI').onclick = () => this.send('copy');
            $('mqUseLocal').onclick = () => {
                if (!this.sameClient()) this.send('connect');
                this.show(false);
            };
            $('mqLogTab').onclick = () => this.monitor(false);
            $('mqPeersTab').onclick = () => this.monitor(true);
            $('mqLogFollow').onclick = () => {
                this.follow = !this.follow;
                $('mqLogFollow').classList.toggle('on',this.follow);
                $('mqLogFollow').setAttribute('aria-pressed',String(this.follow));
                if (this.follow) $('mqServerFeed').scrollTop = $('mqServerFeed').scrollHeight;
            };
            $('mqLogClear').onclick = () => this.send('clear');
            $('mqServerSearch').oninput = () => this.render();
            this.controls();
        }

        show(server, quiet = false) {
            if (server === this.visible) return;
            this.visible = server;
            $('mqServerMode').setAttribute('aria-pressed', String(server));
            $('mqClientMode').setAttribute('aria-pressed', String(!server));
            $('mqServerMain').hidden = $('mqServerForm').hidden = !server;
            $('mqClientMain').hidden = $('mqClientOptions').hidden = server;
            const target = $(server ? 'mqServerMain' : 'mqClientMain');
            const zoom = $('mqWork').querySelector('.pane-button');
            if (zoom) target.querySelector('.bar').append(zoom);
            if (!quiet) {
                if (server) this.send('refresh');
                else $('mqSecret').value = '';
            }
            this.client.render();
        }

        sameClient() {
            const m = this.client.settings;
            return this.client.connected && m && m.broker === this.data.host &&
                m.port === this.data.port && !m.tls;
        }

        updateClient(state) {
            this.replay = !!state.replay;
            this.busy = !!state.active;
            this.controls();
        }

        receive(msg) {
            this.data = msg;
            const live = ['starting','running','stopping'].includes(msg.status);
            const host = $('mqListen'), selected = live ? msg.host : host.value;
            const addresses = new Set(['127.0.0.1',...(msg.addresses || [])]);
            if (live) addresses.add(msg.host);
            const key = [...addresses].join(',');
            if (this.addressKey !== key) {
                this.addressKey = key;
                host.replaceChildren(...[...addresses].map(ip =>
                    new Option(ip + (ip === '127.0.0.1' ? ' · 仅本机' : ' · 局域网'),ip)));
                host.value = addresses.has(selected) ? selected : '127.0.0.1';
            }
            if (live && msg.host) {
                host.value = msg.host;
                $('mqListenPort').value = msg.port;
                $('mqAuth').checked = !!msg.auth;
                $('mqLogin').value = msg.username || '';
            }
            const statuses = {stopped:'未启动',starting:'启动中',running:'运行中',stopping:'停止中',error:'启动失败'};
            const status = $('mqServerStatus');
            const text = statuses[msg.status] || '未启动';
            if (status.textContent !== text) status.textContent = text;
            status.dataset.state = msg.status;
            $('mqServerMode').querySelector('b').hidden = msg.status !== 'running';
            $('mqServerMode').title = '本机服务器 · ' + text;
            $('mqServerError').hidden = !msg.error;
            if ($('mqServerError').textContent !== (msg.error || '')) $('mqServerError').textContent = msg.error || '';
            this.controls();
            this.render();
        }

        controls() {
            const d = this.data, running = d.status === 'running';
            const waiting = d.status === 'starting' || d.status === 'stopping';
            const locked = waiting || running;
            const host = $('mqListen').value;
            const lan = host !== '127.0.0.1';
            if (lan) $('mqAuth').checked = true;
            const auth = $('mqAuth').checked;
            $('mqListen').disabled = $('mqListenPort').disabled = $('mqRefreshIP').disabled = locked;
            $('mqAuth').disabled = locked || lan;
            $('mqAuthFields').hidden = !auth;
            $('mqLogin').disabled = $('mqSecret').disabled = !auth || locked;
            if (!auth) $('mqSecret').value = '';
            $('mqSecret').placeholder = locked ? '已设置' : '仅用于本次启动';
            $('mqScopeInfo').textContent = this.replay && !running ? '请退出回放后启动服务器。' :
                lan ? '仅在可信局域网使用。设备需使用账号和密码，TCP 连接未加密。' :
                '仅本机可连接。要接入开发板，请选择本机的局域网地址。';
            const run = $('mqRun');
            run.disabled = waiting || (this.replay && !running);
            run.classList.toggle('live',running);
            run.lastElementChild.textContent = waiting ? (d.status === 'starting' ? '正在启动…' : '正在停止…') :
                running ? '停止服务器' : '启动服务器';
            const icon = running ? 'stop' : 'radio';
            if (run.firstElementChild.dataset.icon !== icon) setIcon(run.firstElementChild,icon);
            $('mqServerAddress').textContent = 'mqtt://' + host + ':' + ($('mqListenPort').value || '—');
            $('mqCopyURI').disabled = !running;
            const same = this.sameClient();
            const connect = $('mqUseLocal');
            connect.disabled = !running || (!same && (this.replay || this.busy));
            connect.lastElementChild.textContent = same ? '查看客户端' : '连接本机';
            connect.title = !running ? '请先启动本机服务器' : same ? '查看当前 MQTT 连接' :
                connect.disabled ? '请先结束当前连接或回放' : '用本窗口的 MQTT 客户端连接此服务器';
        }

        monitor(peers) {
            if (this.peers === peers) return;
            this.peers = peers;
            $('mqLogTab').setAttribute('aria-pressed',String(!peers));
            $('mqPeersTab').setAttribute('aria-pressed',String(peers));
            $('mqLogFollow').hidden = $('mqLogClear').hidden = peers;
            $('mqServerSearch').value = '';
            $('mqServerSearch').placeholder = peers ? '筛选客户端' : '筛选日志';
            $('mqServerFeed').setAttribute('aria-label',peers ? '在线客户端' : '运行日志');
            this.render();
        }

        render() {
            if (!this.visible || $('panels').dataset.screen !== 'mqtt') return;
            const d = this.data, peers = this.peers;
            const clients = d.clients || [], events = d.events || [];
            $('mqOnline').textContent = clients.length;
            $('mqReceived').textContent = (d.received || 0).toLocaleString();
            $('mqSent').textContent = (d.sent || 0).toLocaleString();
            $('mqLogClear').disabled = !events.length;
            const query = $('mqServerSearch').value.trim().toLowerCase();
            const feed = $('mqServerFeed');
            const rows = (peers ? clients : events).filter(e =>
                !query || (peers ? e.id + ' ' + e.peer : e.text).toLowerCase().includes(query));
            if (!rows.length) {
                const empty = make('div','','mq-empty'), icon = make('i','');
                setIcon(icon,peers ? 'net' : 'radio');
                const running = d.status === 'running';
                empty.append(icon,make('strong',query ? '没有匹配的记录' : peers ? '暂无在线客户端' :
                    running ? '等待连接和消息' : '暂无运行日志'));
                if (!query) empty.append(make('span',running ? '可用上方的“连接本机”进行调试' : '启动服务器后，可在这里查看连接和消息活动'));
                feed.replaceChildren(empty);
                return;
            }
            // 复用日志节点，避免实时刷新时打断文本选择。
            const pool = new Map();
            for (const node of feed.children) {
                if (!node.key) continue;
                if (!pool.has(node.key)) pool.set(node.key,[]);
                pool.get(node.key).push(node);
            }
            const nodes = rows.map(row => {
                const key = peers ? 'p'+row.id+'\n'+row.peer : 'l'+row.time+'\n'+row.text;
                const cached = pool.get(key)?.shift();
                if (cached) return cached;
                const line = make('div','',peers ? 'mq-peer' : 'mq-event');
                line.key = key;
                if (peers) line.append(make('strong',row.id),make('span',row.peer));
                else line.append(make('time',new Date(row.time).toLocaleTimeString('zh-CN',{hour12:false})),make('span',row.text));
                return line;
            });
            const keep = new Set(nodes);
            for (const node of [...feed.children]) if (!keep.has(node)) node.remove();
            let cursor = feed.firstElementChild;
            for (const node of nodes) {
                if (cursor !== node) feed.insertBefore(node,cursor);
                cursor = node.nextElementSibling;
            }
            if (!peers && this.follow) feed.scrollTop = feed.scrollHeight;
        }
    };

    window.MqttView = class MqttView {
        constructor(post, toast) {
            this.request = (action, values) => post('mqtt', {action, ...values});
            this.toast = toast;
            this.broker = new BrokerView(post,this);
            this.templates = new Map();
            this.items = [];
            this.filter = '';
            this.follow = true;
            $('mqConnect').onclick = () => this.connected ? post('disconnect') : this.setup();
            for (const button of $('mqVersions').querySelectorAll('button')) {
                button.onclick = () => {
                    const version = button.dataset.version;
                    if (!this.settings || this.connected || this.blocked || $('mqProtocol').value === version) return;
                    this.showVersion(version);
                    this.request('version', {version});
                };
            }
            for (const id of ['mqSetup','mqSubscription','mqTemplateDialog']) {
                $(id).querySelector('button[type=button]').onclick = () => $(id).close();
            }
            for (const tab of $('mqSetupTabs').querySelectorAll('button')) {
                tab.onclick = () => this.setupPage(tab.getAttribute('aria-controls'));
            }
            $('mqSetup').onclose = () => {
                $('mqPassword').value = '';
                $('mqWillPayload').value = '';
            };
            $('mqWillEnabled').onchange = () => this.willControls();
            $('mqForm').oninput = e => e.target.setCustomValidity?.('');
            $('mqTLS').onchange = () => {
                const port = $('mqPort');
                if (['1883','8883'].includes(port.value)) port.value = $('mqTLS').value === 'tls' ? 8883 : 1883;
            };
            $('mqForm').onsubmit = e => {
                e.preventDefault();
                if (!this.settings || this.connected || this.blocked) return;
                for (const field of $('mqForm').elements) {
                    field.setCustomValidity?.('');
                    if (field.willValidate && !field.validity.valid) return this.invalid(field);
                }
                const {cleanSession, autoReconnect, connectTimeout, sessionExpiry, will} = this.extraSettings();
                const config = {
                    broker:$('mqHost').value.trim(), port:Number($('mqPort').value),
                    username:$('mqUser').value, password:$('mqPassword').value,
                    tls:$('mqTLS').value === 'tls', clientId:$('mqClient').value,
                    keepAlive:Number($('mqKeep').value), version:$('mqProtocol').value,
                    cleanSession, autoReconnect, connectTimeout, sessionExpiry,
                    topic:$('mqTopic').value, qos:Number($('mqQos').value)
                };
                if (!config.broker || /[\s/@?#]/.test(config.broker))
                    return this.invalid($('mqHost'),'请输入主机名或 IP 地址，不含协议前缀');
                if ((!cleanSession || (config.version === '5.0' && sessionExpiry > 0)) && !config.clientId.trim())
                    return this.invalid($('mqClient'),'保留或恢复会话需填写固定 Client ID');
                if (will.enabled) {
                    if (!validTopic(will.topic)) return this.invalid($('mqWillTopic'),'遗嘱主题不能含有 + 或 #');
                    const payload = $('mqWillPayload').value;
                    const {count,error} = payloadInfo(will.format, payload);
                    if (error || !count) return this.invalid($('mqWillPayload'),error || '请填写遗嘱内容');
                    config.will = {topic:will.topic,format:will.format,qos:will.qos,retain:will.retain,enabled:true,payload};
                }
                $('mqPassword').value = '';
                $('mqWillPayload').value = '';
                $('mqSetup').close();
                this.request('connect', {config});
            };
            $('mqAdd').onclick = () => {
                $('mqFilter').value = '';
                $('mqSubscription').showModal();
                $('mqFilter').focus();
            };
            $('mqSubForm').onsubmit = e => {
                e.preventDefault();
                const topic = $('mqFilter').value;
                const levels = topic.split('/');
                if (!topic || levels.some((s,i) => (s.includes('+') && s !== '+') ||
                    (s.includes('#') && (s !== '#' || i !== levels.length - 1))))
                    return toast('通配符需单独占一层，# 只能放在末尾', true);
                this.request('subscribe', {topic, qos:Number($('mqSubQos').value)});
                $('mqSubscription').close();
            };
            $('mqClear').onclick = () => this.clear();
            $('mqFollow').onclick = () => {
                this.follow = !this.follow;
                $('mqFollow').classList.toggle('on',this.follow);
                $('mqFollow').setAttribute('aria-pressed', String(this.follow));
                this.render();
            };
            for (const id of ['mqSearch','mqDirection','mqDisplay']) $(id).oninput = () => this.render();
            for (const id of ['mqTopic','mqFormat','mqPayload']) $(id).oninput = () => this.validate();
            $('mqPretty').onclick = () => {
                try {
                    $('mqPayload').value = JSON.stringify(JSON.parse($('mqPayload').value), null, 2);
                    this.validate();
                } catch { toast('请检查 JSON 格式', true); }
            };
            $('mqPublish').onclick = () => {
                if (!this.validate()) return;
                this.request('publish', this.draft());
            };
            $('mqTemplates').onclick = () => {
                $('mqTemplateName').value = '';
                this.templateList();
                $('mqTemplateDialog').showModal();
                $('mqTemplateName').focus();
            };
            $('mqTemplateName').oninput = () => this.templateControls();
            $('mqTemplateForm').onsubmit = e => {
                e.preventDefault();
                this.templateControls();
                if ($('mqSaveTemplate').disabled) return;
                this.templates.set($('mqTemplateName').value.trim(),this.draft());
                $('mqTemplateName').value = '';
                this.templateList();
            };
            $('mqPayload').onkeydown = e => {
                if (!wtKeys.pressed(e) || e.key !== 'Enter' || e.isComposing) return;
                e.preventDefault();
                if (!e.repeat) $('mqPublish').click();
            };
        }

        draft() {
            return {topic:$('mqTopic').value, qos:+$('mqQos').value, format:$('mqFormat').value,
                payload:$('mqPayload').value, retain:$('mqRetain').checked};
        }

        templateControls() {
            const {format,topic,payload} = this.draft();
            const {count,error} = payloadInfo(format,payload);
            const name = $('mqTemplateName').value.trim();
            const existing = this.templates.has(name);
            const reason = !validTopic(topic) ? '请先填写有效的发布主题' :
                error || (!count ? '请先在编辑区填写消息' :
                !existing && this.templates.size >= 20 ? '最多保留 20 个模板，请先删除或覆盖已有模板' : '');
            $('mqTemplateHint').textContent = reason || (existing ? '已有同名模板，保存会替换原有内容。' :
                '保存主题、格式、消息内容、QoS 和 Retain 选项。');
            $('mqSaveTemplate').textContent = existing ? '覆盖同名模板' : '保存当前消息';
            $('mqSaveTemplate').disabled = !!reason || !name;
        }

        templateList() {
            this.templateControls();
            const list = $('mqTemplateList');
            list.replaceChildren();
            for (const [name,item] of this.templates) {
                const row = make('div','','mq-row mq-template');
                const info = make('div','');
                const meta = [item.topic, item.format === 'text' ? '文本' : item.format.toUpperCase(), 'QoS ' + item.qos];
                if (item.retain) meta.push('Retain');
                info.append(make('strong',name), make('small',meta.join(' · ')));
                info.title = name + '\n' + meta.join(' · ');
                const load = make('button','载入');
                load.onclick = () => {
                    $('mqTopic').value = item.topic;
                    $('mqQos').value = item.qos;
                    $('mqFormat').value = item.format;
                    $('mqPayload').value = item.payload;
                    $('mqRetain').checked = item.retain;
                    this.validate();
                    $('mqTemplateDialog').close();
                    $('mqPayload').focus();
                };
                const remove = make('button','','icon');
                const icon = make('i','');
                setIcon(icon,'trash');
                remove.append(icon);
                remove.title = '删除模板 ' + name;
                remove.setAttribute('aria-label',remove.title);
                remove.onclick = () => {
                    this.templates.delete(name);
                    this.templateList();
                };
                row.append(info,load,remove);
                list.append(row);
            }
        }

        setupPage(id) {
            for (const tab of $('mqSetupTabs').querySelectorAll('button')) {
                const page = tab.getAttribute('aria-controls');
                tab.setAttribute('aria-pressed',String(page === id));
                $(page).hidden = page !== id;
            }
        }

        invalid(field, message = '') {
            this.setupPage(field.closest('.mq-fields').id);
            field.setCustomValidity(message);
            field.reportValidity();
        }

        willControls() {
            for (const field of $('mqWill').querySelectorAll('input:not(#mqWillEnabled),select,textarea'))
                field.disabled = !$('mqWillEnabled').checked;
        }

        // CLI 和设置只读取遗嘱元数据、模板名，不回传消息正文。
        extraSettings() {
            const m = this.settings || {}, editing = $('mqSetup').open, w = m.will || {};
            return {
                cleanSession: editing ? $('mqClean').checked : m.cleanSession !== false,
                autoReconnect: editing ? $('mqReconnect').checked : !!m.autoReconnect,
                connectTimeout: editing ? +$('mqTimeout').value : m.connectTimeout ?? 10,
                sessionExpiry: editing ? +$('mqExpiry').value : m.sessionExpiry ?? 0,
                reconnecting: !!m.reconnecting, retryIn:m.retryIn || 0,
                will: {
                    enabled: editing ? $('mqWillEnabled').checked : !!w.enabled,
                    topic: editing ? $('mqWillTopic').value : w.topic || '',
                    qos: editing ? +$('mqWillQos').value : w.qos || 0,
                    retain: editing ? $('mqWillRetain').checked : !!w.retain,
                    format: editing ? $('mqWillFormat').value : w.format || 'text',
                    hasPayload: editing ? !!$('mqWillPayload').value : !!w.hasPayload
                },
                templateCount:this.templates.size, templateNames:[...this.templates.keys()]
            };
        }

        showVersion(version) {
            $('mqProtocol').value = version;
            const locked = this.connected || this.blocked;
            $('mqVersions').title = locked ? '结束当前连接或回放后可切换协议版本' : '选择 MQTT 协议版本';
            for (const button of $('mqVersions').querySelectorAll('button')) {
                button.setAttribute('aria-pressed', String(button.dataset.version === version));
                button.disabled = locked;
            }
        }

        setup() {
            const m = this.settings;
            if (!m || this.connected || this.blocked) return;
            if ($('mqTopic').value && !validTopic($('mqTopic').value)) {
                $('mqTopic').focus();
                return this.toast('请先修改编辑区的发布主题，不能含有 + 或 #', true);
            }
            $('mqHost').value = m.broker;
            $('mqPort').value = m.port;
            $('mqClient').value = m.clientId;
            $('mqTLS').value = m.tls ? 'tls' : 'tcp';
            $('mqKeep').value = m.keepAlive;
            $('mqUser').value = m.username;
            $('mqTimeout').value = m.connectTimeout ?? 10;
            $('mqReconnect').checked = !!m.autoReconnect;
            $('mqClean').checked = m.cleanSession !== false;
            const v5 = $('mqProtocol').value === '5.0';
            $('mqCleanLabel').textContent = v5 ? '全新会话 · Clean Start' : '清除会话 · Clean Session';
            $('mqCleanHint').textContent = v5 ?
                '关闭后用固定 Client ID 恢复上次会话。过期时间为 0 时，断开即清除会话。' :
                '关闭后用固定 Client ID 恢复服务器上的订阅与离线消息。';
            $('mqExpiry').value = m.sessionExpiry ?? 0;
            $('mqExpiryField').hidden = $('mqExpiry').disabled = !v5;
            $('mqWillEnabled').checked = $('mqWillRetain').checked = false;
            $('mqWillFormat').value = 'text';
            $('mqWillQos').value = 0;
            $('mqWillTopic').value = $('mqWillPayload').value = '';
            this.willControls();
            this.setupPage('mqBasic');
            $('mqSetup').showModal();
            $('mqHost').focus();
        }

        update(s) {
            const m = s.mqtt;
            if (!m) return this.broker.updateClient(s);
            const connected = !!(s.active && s.source === 'mqtt');
            const blocked = !!(s.replay || (s.active && !connected));
            const status = s.replay ? '只读回放' : blocked ? '其他数据源使用中' :
                !connected ? '未连接' : s.ready ? '已连接' : !m.reconnecting ? '连接中' :
                m.retryIn ? m.retryIn + ' 秒后重连' : '重连中';
            const signature = JSON.stringify([status, m]);
            if (signature === this.signature) return;
            this.signature = signature;
            if (blocked || (this.connected && !connected)) $('mqRetain').checked = false;
            this.connected = connected;
            this.ready = connected && s.ready && !blocked;
            this.blocked = blocked;
            $('mqConnect').textContent = !connected ? '配置并连接' : m.reconnecting ? '停止重连' : '断开连接';
            $('mqConnect').classList.toggle('live', connected);
            $('mqAdd').disabled = blocked || (connected && !this.ready);
            $('mqConnect').disabled = blocked;
            $('mqStatus').textContent = status;
            $('mqStatus').previousElementSibling.classList.toggle('live', this.ready);
            $('mqAddress').textContent = m.broker + ':' + m.port;
            $('mqAddress').title = $('mqAddress').textContent;
            $('mqTransport').textContent = m.tls ? 'TLS' : 'TCP';
            this.showVersion(m.version || '3.1.1');
            if ((connected || blocked) && $('mqSetup').open) $('mqSetup').close();
            $('mqId').textContent = m.effectiveClientId || m.clientId || '自动生成 Client ID';
            $('mqId').title = $('mqId').textContent;
            if (!this.settings || this.settings.topic !== m.topic) $('mqTopic').value = m.topic;
            if (!this.settings || this.settings.qos !== m.qos) $('mqQos').value = m.qos;
            this.settings = m;
            this.broker.updateClient(s);
            if (!m.subscriptions.some(t => t.topic === this.filter)) this.filter = '';
            this.topics();
            this.validate();
            this.render();
        }

        topics() {
            const list = $('mqTopics');
            list.replaceChildren();
            for (const entry of [null,...this.settings.subscriptions]) {
                const topic = entry?.topic || '';
                const row = make('div','','mq-topic');
                row.classList.toggle('selected',topic === this.filter);
                const filter = make('button','','mq-filter');
                filter.title = topic || '全部消息';
                filter.setAttribute('aria-pressed', String(topic === this.filter));
                filter.append(make('span', filter.title));
                filter.onclick = () => { this.filter = topic; this.topics(); this.render(); };
                row.append(filter);
                if (entry) {
                    filter.append(make('small', 'QoS ' + entry.qos + '  ·  ' + (labels[entry.state] || '等待中')));
                    const remove = make('button','','icon');
                    const icon = make('i','');
                    setIcon(icon,'close');
                    remove.append(icon);
                    remove.title = '取消订阅 ' + topic;
                    remove.disabled = $('mqAdd').disabled || ['pending','unsubscribing'].includes(entry.state);
                    remove.onclick = () => this.request('unsubscribe', {topic});
                    row.append(remove);
                }
                list.append(row);
            }
        }

        validate() {
            const format = $('mqFormat').value, input = $('mqPayload').value;
            const topic = $('mqTopic').value;
            let {error,count} = payloadInfo(format,input);
            if (topic && !validTopic(topic)) error = '发布主题无效';
            $('mqPretty').hidden = format !== 'json';
            $('mqBytes').textContent = error || count + ' B';
            $('mqPublish').disabled = !!error || !count || !topic || !this.ready;
            return !$('mqPublish').disabled;
        }

        clear() {
            this.items = [];
            this.bytes = this.skipped = 0;
            this.render();
        }

        append(msg) {
            this.skipped = (this.skipped || 0) + msg.skipped;
            for (const item of msg.items) {
                const bytes = Uint8Array.from(atob(item.payload), x => x.charCodeAt(0));
                this.items.push({...item, payload:bytes, text:utf8.decode(bytes)});
                this.bytes = (this.bytes || 0) + bytes.length;
                while (this.items.length > 500 || this.bytes > 4 * 1024 * 1024) {
                    this.bytes -= this.items.shift().payload.length;
                    ++this.skipped;
                }
            }
            this.render();
        }

        message(item) {
            const mode = $('mqDisplay').value;
            if (item.node && item.mode === mode) return item.node;
            const el = make('article','',item.dir === 'TX' ? 'mq-message tx' : 'mq-message');
            const meta = make('div','','mq-meta');
            const title = make('strong',item.topic);
            title.title = item.topic;
            const date = new Date(item.time);
            const clock = date.toTimeString().slice(0,8) + '.' + String(date.getMilliseconds()).padStart(3,'0');
            meta.append(make('em',item.dir),title,make('span',clock),make('span',item.size + ' B'));
            const cut = item.size > item.payload.length;
            const binary = mode === 'hex' || (mode === 'auto' && /[\0-\x08\x0e-\x1f\ufffd]/.test(item.text));
            let value = binary ? hex(item.payload) : item.text;
            if (mode === 'auto' && !cut && !binary && /^\s*[\[{]/.test(value)) {
                try { value = JSON.stringify(JSON.parse(value),null,2); } catch { /* 保留原文 */ }
            }
            if (!cut && item.size && item.topic.length < 1024) {
                const edit = make('button','载入','quiet');
                edit.title = '载入到发布编辑器，不会自动发送';
                edit.onclick = () => {
                    $('mqTopic').value = item.topic;
                    $('mqFormat').value = binary ? 'hex' : 'text';
                    $('mqPayload').value = binary ? hex(item.payload) : item.text;
                    $('mqRetain').checked = false;
                    this.validate();
                    $('mqPayload').focus();
                };
                meta.append(edit);
            }
            el.append(meta,make('pre',value + (cut ? '\n… 仅预览前 32 KiB' : '')));
            item.mode = mode;
            item.node = el;
            return el;
        }

        render() {
            if ($('panels').dataset.screen !== 'mqtt') return;
            if (this.broker.visible) return this.broker.render();
            const query = $('mqSearch').value.toLowerCase(), dir = $('mqDirection').value;
            const rows = this.items.filter(it => (!dir || it.dir === dir) && matches(it.topic, this.filter) &&
                (!query || it.text.toLowerCase().includes(query) || it.topic.toLowerCase().includes(query)));
            const feed = $('mqFeed');
            $('mqCount').textContent = rows.length + (this.skipped ? ' · 已跳过 ' + this.skipped : '');
            if (!rows.length) {
                const empty = make('div','','mq-empty'), icon = make('i','');
                setIcon(icon,'layers');
                empty.append(icon,make('strong',this.items.length ? '没有匹配的消息' :
                    this.ready ? '等待消息' : this.blocked ? '当前会话不可用' : '连接 MQTT 服务器'));
                if (!this.items.length)
                    empty.append(make('span',this.blocked ? '请新建会话，或结束当前连接与回放' :
                        this.ready ? '订阅一个主题，或发布第一条消息' : '在左侧配置连接和订阅主题'));
                feed.replaceChildren(empty);
                return;
            }
            // 复用已有节点，持续接收时不打断正在查看或选择的文本。
            let cursor = feed.firstElementChild;
            for (const row of rows) {
                const el = this.message(row);
                if (el !== cursor) feed.insertBefore(el,cursor);
                cursor = el.nextElementSibling;
            }
            while (cursor) {
                const next = cursor.nextElementSibling;
                cursor.remove();
                cursor = next;
            }
            if (this.follow) feed.scrollTop = feed.scrollHeight;
        }
    };
})();
