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
        let error = '', count = 0;
        if (format === 'hex') {
            for (const token of input.split(/[\s,，]+/).filter(Boolean)) {
                const digits = token.replace(/^0x/i,'');
                if (!/^[0-9a-f]+$/i.test(digits) || digits.length % 2) {
                    error = 'HEX 字节不完整';
                    break;
                }
                count += digits.length / 2;
            }
        } else {
            count = encoder.encode(input).length;
            if (format === 'json' && input) {
                try { JSON.parse(input); } catch { error = 'JSON 格式无效'; }
            }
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

    // 主题计数只使用本窗口收到的预览事件，不将它当成服务端投递总量。
    // 预览正文可淘汰；每个主题独立保留收发计数和最近一秒的 100 ms 分桶。
    class TopicCounter {
        constructor() {
            this.rx = this.tx = this.last = 0;
            this.rate = new Map();
        }
        add(item, tick) {
            if (item.dir === 'TX') this.tx++; else this.rx++;
            this.last = item.time;
            this.prune(tick);
            this.rate.set(tick, (this.rate.get(tick) || 0) + 1);
        }
        prune(tick) {
            for (const index of this.rate.keys()) if (index <= tick - 10) this.rate.delete(index);
        }
        values(tick) {
            this.prune(tick);
            let perSecond = 0;
            for (const count of this.rate.values()) perSecond += count;
            return {rx:this.rx,tx:this.tx,last:this.last,perSecond};
        }
    }

    function topicNode(name, path) {
        return {name,path,rx:0,tx:0,last:0,perSecond:0,children:new Map()};
    }

    function topicTree(stats, tick) {
        const root = topicNode('', null);
        for (const [topic,stat] of stats) {
            const value = stat.values(tick);
            let node = root;
            const levels = topic.split('/');
            // 极深的主题将尾部折叠为一段，限制每次刷新生成的节点数。
            if (levels.length > 10) levels.push(levels.splice(9).join('/'));
            for (const name of levels) {
                const path = node.path === null ? name : node.path + '/' + name;
                if (!node.children.has(name)) node.children.set(name, topicNode(name,path));
                node = node.children.get(name);
                node.rx += value.rx;
                node.tx += value.tx;
                node.last = Math.max(node.last,value.last);
                node.perSecond += value.perSecond;
            }
        }
        return root;
    }

    // 单独确认变更操作，按 Esc 或取消不会发送请求。
    function confirmAction(title, note, action, accept, editName) {
        const dialog = make('dialog','','mq-confirm');
        dialog.id = 'mqConfirm';
        dialog.setAttribute('aria-label',title);
        const form = make('form','');
        form.append(make('h2',title),make('p',note));
        let name;
        if (editName !== undefined) {
            name = make('input','');
            name.id = 'mqProfileName';
            name.maxLength = 48;
            name.required = true;
            name.value = editName;
            name.placeholder = '填写配置名称';
            name.setAttribute('aria-label','配置名称');
            form.append(name);
        }
        const row = make('div','','mq-row');
        const cancel = make('button','取消');
        cancel.type = 'button';
        cancel.onclick = () => dialog.close();
        const ok = make('button',action,'primary');
        ok.type = 'submit';
        row.append(cancel,ok);
        form.append(row);
        form.onsubmit = e => {
            e.preventDefault();
            const value = name?.value.trim();
            if (name && !value) return name.focus();
            dialog.close();
            accept(value);
        };
        dialog.append(form);
        dialog.onclose = () => dialog.remove();
        document.body.append(dialog);
        dialog.showModal();
        if (name) name.select();
        else cancel.focus();
    }

    window.MqttView = class MqttView {
        constructor(post, toast) {
            this.request = (action, values) => post('mqtt', {action, ...values});
            this.toast = toast;
            this.broker = new BrokerView(post,this);
            this.templates = new Map();
            this.buildTopicView();
            this.buildProfiles();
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
                this.profile = null;
                if (this.settings) this.showVersion(this.settings.version || '3.1.1');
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
                if (!this.validConnection(true)) return;
                const {will} = this.extraSettings();
                const config = {...this.connection(),password:$('mqPassword').value};
                if (will.enabled) {
                    if (!validTopic(will.topic)) return this.invalid($('mqWillTopic'),'遗嘱主题不能含有 + 或 #');
                    const payload = $('mqWillPayload').value;
                    const {count,error} = payloadInfo(will.format, payload);
                    if (error || !count) return this.invalid($('mqWillPayload'),error || '请填写遗嘱内容');
                    config.will = {topic:will.topic,format:will.format,qos:will.qos,retain:will.retain,enabled:true,payload};
                }
                $('mqPassword').value = '';
                $('mqWillPayload').value = '';
                // 确认连接才切换目标，取消配置对话框仍保留编辑中的草稿。
                if (this.profile) {
                    $('mqTopic').value = config.topic;
                    $('mqQos').value = config.qos;
                    $('mqRetain').checked = false;
                    this.validate();
                }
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

        buildTopicView() {
            const header = $('mqAdd').parentElement;
            const tabs = make('div','','mq-switch');
            tabs.id = 'mqTopicTabs';
            tabs.setAttribute('role','group');
            tabs.setAttribute('aria-label','主题视图');
            header.querySelector('h2').replaceWith(tabs);
            const tree = make('div','');
            tree.id = 'mqTree';
            tree.hidden = true;
            $('mqTopics').after(tree);
            this.treeRows = new Map();
            this.collapsed = new Set();
            this.topicStats = new Map();
            this.total = new TopicCounter();
            this.topicView = 'subscriptions';
            for (const [id,label] of [['subscriptions','订阅主题'],['tree','主题树']]) {
                const button = make('button',label);
                button.type = 'button';
                button.dataset.view = id;
                button.setAttribute('aria-pressed', String(id === this.topicView));
                button.onclick = () => {
                    if (this.topicView === id) return;
                    this.topicView = id;
                    for (const tab of tabs.children) tab.setAttribute('aria-pressed', String(tab === button));
                    $('mqTopics').hidden = id === 'tree';
                    tree.hidden = id !== 'tree';
                    this.filter = '';
                    if (this.settings) this.topics();
                    this.render();
                };
                tabs.append(button);
            }
            $('mqClear').title = '清空消息预览和主题统计';
            $('mqClear').setAttribute('aria-label',$('mqClear').title);
            // 仅在树视图可见且有新消息时短时刷新，静止期间不保留定时器。
            this.rateTick = () => {
                this.rateTimer = null;
                if (this.topicView !== 'tree' || this.broker.visible || $('panels').dataset.screen !== 'mqtt') return;
                this.drawTree();
            };
        }

        topicSummary() {
            const tick = Math.floor(performance.now() / 100);
            const topics = [...this.topicStats].sort((a,b)=>b[1].last-a[1].last).slice(0,24)
                .map(([topic,stat]) => ({topic,...stat.values(tick)}));
            return {...this.total.values(tick),tracked:this.topicStats.size,topics};
        }

        drawTree() {
            const target = $('mqTree');
            const tick = Math.floor(performance.now() / 100);
            if (this.rateTimer && this.lastTreeTick === tick && this.lastTreeFilter === this.filter) return;
            this.lastTreeTick = tick;
            this.lastTreeFilter = this.filter;
            const total = this.total.values(tick);
            const root = topicTree(this.topicStats,tick);
            const old = this.treeRows;
            const rows = new Map();
            // 以节点的路径保留选中状态。节点由叶子变成分支时同步更新实际筛选。
            const selectedPath = this.filter ? this.filter.replace(/\/#$/, '') : null;
            let next = target.firstElementChild;
            const add = (node,level) => {
                const {path,name,rx,tx,last,perSecond,children} = node;
                const top = path === null;
                const branch = !top && children.size > 0;
                const collapsed = branch && this.collapsed.has(path);
                const filter = top ? '' : branch ? path + '/#' : path;
                if (path === selectedPath) this.filter = filter;
                const row = old.get(path) || make('div','','mq-topic mq-branch');
                if (!row.firstChild) {
                    const toggle = make('button','','mq-fold');
                    toggle.onclick = () => {
                        if (!this.collapsed.delete(path)) this.collapsed.add(path);
                        this.lastTreeTick = -1;
                        this.render();
                    };
                    const select = make('button','','mq-filter');
                    select.append(make('span',top ? '全部消息' : name || '（空层）'),make('small',''));
                    select.onclick = () => { this.filter = select.dataset.filter; this.render(); };
                    row.append(toggle,select);
                }
                const [toggle,select] = row.children;
                row.style.paddingLeft = (top ? 8 : Math.min(level * 11,56)) + 'px';
                row.classList.toggle('selected',filter === this.filter);
                toggle.hidden = top;
                toggle.disabled = !branch;
                toggle.textContent = !branch ? '·' : collapsed ? '›' : '⌄';
                toggle.setAttribute('aria-expanded',String(!collapsed));
                toggle.setAttribute('aria-label',(collapsed ? '展开 ' : '收起 ') + (path || '主题'));
                const stamp = last ? new Date(last).toTimeString().slice(0,8) : '—';
                select.title = (top ? '本窗口预览，最多跟踪最近 256 个主题' : filter) +
                    '\n接收 ' + rx + ' · 发布 ' + tx + ' · 最近 ' + stamp;
                select.dataset.filter = filter;
                select.setAttribute('aria-pressed',String(filter === this.filter));
                const meta = (rx+tx) + ' 条 · ' + perSecond + '/s · ' + stamp;
                if (select.lastChild.textContent !== meta) select.lastChild.textContent = meta;
                if (row !== next) target.insertBefore(row,next);
                next = row.nextElementSibling;
                rows.set(path,row);
                if (!collapsed) for (const child of children.values()) add(child,level + 1);
            };
            add({...root,...total},-1);
            while (next) {
                const obsolete = next;
                next = next.nextElementSibling;
                obsolete.remove();
            }
            this.treeRows = rows;
            if (!rows.has(selectedPath)) {
                // 被折叠或已从最近 256 个主题中淘汰，避免留下不可见的过滤条件。
                this.filter = '';
                const all = rows.get(null);
                all.classList.add('selected');
                all.lastElementChild.setAttribute('aria-pressed','true');
            }
            this.lastTreeFilter = this.filter;
            if (!this.rateTimer && total.perSecond) this.rateTimer = setTimeout(this.rateTick,300);
        }

        buildProfiles() {
            const row = make('div','','wide mq-row');
            row.id = 'mqProfileBar';
            const select = make('select','');
            select.id = 'mqProfiles';
            select.setAttribute('aria-label','服务器配置');
            select.onchange = () => {
                this.profile = this.settings?.profiles?.[select.value];
                this.fillConnection(this.profile || this.settings);
                this.profileControls();
            };
            const save = make('button','另存配置');
            save.type = 'button';
            save.id = 'mqProfileSave';
            save.onclick = () => {
                if (!this.validConnection(false)) return;
                const config = this.connection();
                confirmAction('保存服务器配置','保存连接参数、订阅列表和发布主题。同名配置将被覆盖，不保存密码和遗嘱。','保存',name => {
                    this.savedName = name;
                    this.request('saveProfile',{name,config});
                },select.value);
            };
            const remove = make('button','删除');
            remove.type = 'button';
            remove.id = 'mqProfileRemove';
            remove.onclick = () => {
                const name = select.value;
                if (name) confirmAction('删除服务器配置','删除「' + name + '」？当前连接参数仍可编辑。','删除',
                    () => this.request('removeProfile',{name}));
            };
            row.append(select,save,remove);
            $('mqBasic').prepend(row);

            const clear = make('button','清除保留','quiet');
            clear.id = 'mqClearRetained';
            clear.title = '发布一条空的保留消息，清除服务器上该主题的保留值';
            clear.disabled = true;
            clear.onclick = () => {
                const topic = $('mqTopic').value;
                if (!this.ready || !validTopic(topic)) return;
                confirmAction('清除服务器保留消息','向 ' + $('mqAddress').textContent + ' 的主题「' + topic +
                    '」发布空的 QoS 1 保留消息。在线订阅者也会收到空消息。','确认清除',() => {
                    if (this.ready && $('mqTopic').value === topic)
                        this.request('clearRetained',{topic,confirmTopic:topic});
                });
            };
            $('mqRetain').closest('label').after(clear);
        }

        profileControls() {
            const select = $('mqProfiles');
            const saved = this.settings?.profiles || {};
            const previous = this.savedName || select.value;
            this.savedName = '';
            select.replaceChildren(new Option('当前连接参数', ''));
            for (const name of Object.keys(saved)) select.add(new Option(name,name));
            select.value = Object.hasOwn(saved,previous) ? previous : '';
            $('mqProfileRemove').disabled = !select.value;
            $('mqProfileSave').textContent = select.value ? '保存配置' : '另存配置';
            if (!select.value) this.profile = null;
        }

        connection() {
            const {cleanSession, autoReconnect, connectTimeout, sessionExpiry} = this.extraSettings();
            const m = this.profile;
            const config = {
                broker:$('mqHost').value.trim(), port:Number($('mqPort').value),
                username:$('mqUser').value, tls:$('mqTLS').value === 'tls', clientId:$('mqClient').value,
                keepAlive:Number($('mqKeep').value), version:$('mqProtocol').value,
                cleanSession, autoReconnect, connectTimeout, sessionExpiry,
                topic:m ? m.topic : $('mqTopic').value, qos:m ? m.qos : Number($('mqQos').value)
            };
            if (m) config.subscriptions = m.subscriptions;
            return config;
        }

        validConnection(includeWill) {
            for (const field of $('mqForm').elements) {
                if (!includeWill && field.closest('#mqWill')) continue;
                field.setCustomValidity?.('');
                if (field.willValidate && !field.validity.valid) return this.invalid(field);
            }
            const config = this.connection();
            if (!config.broker || /[\s/@?#]/.test(config.broker))
                return this.invalid($('mqHost'),'请输入主机名或 IP 地址，不含协议前缀');
            if ((!config.cleanSession || (config.version === '5.0' && config.sessionExpiry > 0)) && !config.clientId.trim())
                return this.invalid($('mqClient'),'保留或恢复会话需填写固定 Client ID');
            return true;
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
                topicView:this.topicView, topicStats:this.topicSummary(),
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
            this.profile = null;
            this.savedName = '';
            $('mqProfiles').value = '';
            this.profileControls();
            this.fillConnection(m);
            $('mqSetup').showModal();
            $('mqHost').focus();
        }

        fillConnection(m) {
            $('mqProtocol').value = m.version || '3.1.1';
            $('mqPassword').value = '';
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
            if (!$('mqSetup').open) this.showVersion(m.version || '3.1.1');
            if (!this.ready && !$('mqSetup').open) $('mqConfirm')?.close();
            if ((connected || blocked) && $('mqSetup').open) $('mqSetup').close();
            $('mqId').textContent = m.effectiveClientId || m.clientId || '自动生成 Client ID';
            $('mqId').title = $('mqId').textContent;
            if (!this.settings || this.settings.topic !== m.topic) $('mqTopic').value = m.topic;
            if (!this.settings || this.settings.qos !== m.qos) $('mqQos').value = m.qos;
            this.settings = m;
            this.broker.updateClient(s);
            if ($('mqSetup').open) this.profileControls();
            if (this.topicView !== 'tree' && !m.subscriptions.some(t => t.topic === this.filter)) this.filter = '';
            this.topics();
            this.validate();
            this.render();
        }

        topics() {
            const list = $('mqTopics');
            list.replaceChildren();
            for (const topic of this.settings.pendingUnsubscribes || []) {
                if (this.settings.subscriptions.some(item => item.topic === topic)) continue;
                const row = make('div','','mq-topic mq-pending');
                row.title = topic;
                row.append(make('span',topic),make('small',this.ready ? '等待退订确认' : '重连后退订'));
                list.append(row);
            }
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
            $('mqClearRetained').disabled = !this.ready || !validTopic(topic);
            $('mqPublish').disabled = !!error || !count || !topic || !this.ready;
            return !$('mqPublish').disabled;
        }

        clear() {
            this.items = [];
            this.bytes = this.skipped = 0;
            this.total = new TopicCounter();
            this.topicStats.clear();
            this.collapsed.clear();
            this.lastTreeTick = -1;
            if (this.topicView === 'tree') this.filter = '';
            this.render();
        }

        append(msg) {
            this.skipped = (this.skipped || 0) + (msg.skipped || 0);
            const tick = Math.floor(performance.now() / 100);
            for (const item of msg.items) {
                const bytes = Uint8Array.from(atob(item.payload), x => x.charCodeAt(0));
                this.total.add(item,tick);
                if (!this.topicStats.has(item.topic)) {
                    this.lastTreeTick = -1;
                    if (this.topicStats.size >= 256) {
                        let oldest;
                        for (const [name,stat] of this.topicStats)
                            if (oldest === undefined || stat.last < this.topicStats.get(oldest).last) oldest = name;
                        this.topicStats.delete(oldest);
                        if (this.collapsed.size > 256) this.collapsed.clear();
                    }
                    this.topicStats.set(item.topic,new TopicCounter());
                }
                this.topicStats.get(item.topic).add(item,tick);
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
                    // textarea 会把 CR/CRLF 归一化，文本显示也可能替换无效 UTF-8。
                    // 以实际编辑器回读的字节为准，不能原样往返时自动改用 HEX。
                    const editor = $('mqPayload');
                    if (!binary) editor.value = item.text;
                    const encoded = binary ? null : encoder.encode(editor.value);
                    const exact = encoded && encoded.length === item.payload.length &&
                        encoded.every((byte,i) => byte === item.payload[i]);
                    $('mqFormat').value = exact ? 'text' : 'hex';
                    if (!exact) editor.value = hex(item.payload);
                    $('mqRetain').checked = false;
                    this.validate();
                    $('mqPayload').focus();
                };
                meta.append(edit);
            }
            el.append(meta,make('pre',item.size ? value + (cut ? '\n… 仅预览前 32 KiB' : '') : '（空消息）'));
            item.mode = mode;
            item.node = el;
            return el;
        }

        render() {
            if ($('panels').dataset.screen !== 'mqtt') return;
            if (this.broker.visible) return this.broker.render();
            if (this.topicView === 'tree') this.drawTree();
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
