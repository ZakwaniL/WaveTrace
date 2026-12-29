// 各协议保留自己的草稿、检索条件和有限收发预览。设备选择、连接和写入由 C++ 再次校验。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const make = (tag, name, text = '') => {
        const node = document.createElement(tag);
        node.className = name;
        node.textContent = text;
        return node;
    };
    function iconButton(icon, title, action) {
        const b = make('button', 'icon');
        b.title = title;
        b.setAttribute('aria-label', title);
        const i = make('i','');
        setIcon(i, icon);
        b.append(i);
        b.onclick = action;
        return b;
    }
    const viewName = source => source === 'server' ? 'tcp' : source;
    const addr = ({address,port}) => (address.includes(':') ? '[' + address + ']' : address) + ':' + port;
    const isPort = s => /^\d{1,5}$/.test(s) && +s > 0 && +s < 65536;
    const isIP = s => s.split('.').length === 4 && s.split('.').every(p => /^(0|[1-9]\d{0,2})$/.test(p) && +p < 256);
    const stats = n => n < 1024 ? n + ' B' : n < 1048576 ? (n/1024).toFixed(1)+' KiB' : (n/1048576).toFixed(1)+' MiB';
    const hex = bytes => Array.from(bytes, b => b.toString(16).padStart(2,'0')).join(' ').toUpperCase();
    const presets = {service:'6e400001',notify:'6e400003',writable:'6e400002'};
    const nus = key => presets[key] + '-b5a3-f393-e0a9-e50e24dcca9e';
    const bleKeys = Object.keys(presets);
    const shortUuid = uuid => uuid.toLowerCase().replace(/^0000([0-9a-f]{4})-0000-1000-8000-00805f9b34fb$/, '$1');
    const gattLabels = {'2a19':'电池电量','2a00':'设备名','2a29':'厂商名称','2a24':'型号','2a26':'固件版本'};
    const names = {tcp:'TCP',udp:'UDP',ble:'蓝牙 BLE'};
    const labels = {tcp:'连接服务器',server:'开始监听',udp:'绑定本地端口',ble:'连接设备'};
    const enc = new TextEncoder();

    class Channel {
        constructor(name, post, toast) {
            this.name = this.source = name;
            this.toast = toast;
            this.request = (action, params = {}) => post('channel', {source:this.source, action, ...params});
            const root = this.root = $(name);
            const q = this.q = cls => root.querySelector('.ch-' + cls);
            root.append($('channelView').content.cloneNode(true));
            for (const icon of root.querySelectorAll('.mq-main i[data-icon]')) setIcon(icon,icon.dataset.icon);
            const status = make('span','ch-status');
            this.led = make('b','led');
            this.status = make('span','');
            status.append(this.led, this.status);
            q('title').append(status);
            const counter = make('div','ch-stats');
            counter.innerHTML = '<div><span>接收 RX<b></b><small></small></span><span>发送 TX<b></b><small></small></span></div>';
            root.querySelector('aside').append(counter);
            this.counters = counter.querySelectorAll('span');
            this.empty = root.querySelector('.mq-empty');
            setIcon(this.empty.querySelector('i'), name === 'ble' ? 'bluetooth' : name);
            this.connect = q('connect');
            this.search = q('search');
            this.draft = q('payload');
            this.feed = q('feed');
            this.entries = q('entries');
            this.history = [];
            this.recent = new Map();
            this.follow = true;
            this.inputs = {};
            this.config = {};
            this.clear();
            this.connect.onclick = () => this.toggle();
            this.connect.disabled = true;
            q('clear').onclick = () => this.clear();
            q('follow').onclick = () => {
                this.follow = !this.follow;
                q('follow').classList.toggle('on',this.follow);
                q('follow').setAttribute('aria-pressed',String(this.follow));
                if (this.follow) this.feed.scrollTop = this.feed.scrollHeight;
            };
            q('freeze').onclick = () => this.pause(!this.frozen);
            for (const key of ['search','direction','display']) q(key).oninput = () => this.render(true);
            q('history').onchange = () => {
                const cmd = this.history[q('history').selectedIndex - 1];
                if (cmd) this.restore(cmd);
                q('history').selectedIndex = 0;
            };
            q('send').onclick = () => this.send();
            this.draft.onkeydown = e => {
                if (e.key === 'Enter' && wtKeys.pressed(e) && !e.isComposing) {
                    e.preventDefault();
                    e.stopPropagation();
                    if (!e.repeat) q('send').click();
                }
            };
            for (const key of ['payload','format','encoding','ending']) q(key).oninput = () => {
                this.validate();
                if (key === 'encoding') this.render(true);
            };
            q('repeat').onclick = () => {
                this.stop();
                const open = q('timing').hidden;
                q('timing').hidden = !open;
                q('repeat').setAttribute('aria-expanded',String(open));
                q('repeat').classList.toggle('on',open);
            };
            q('start').onclick = () => this.timer ? this.stop() : this.repeat();
            if (name === 'tcp') {
                $('tcpMode').querySelectorAll('button').forEach(b => b.onclick = () => {
                    if (this.active) return;
                    this.source = b.dataset.role;
                    this.refresh();
                });
            } else if (name === 'udp') {
                $('udpApply').onclick = () => this.target($('udpPeer').value.trim(), $('udpPort').value);
                for (const id of ['udpPeer','udpPort']) $(id).oninput = () => {
                    this.stop();
                    this.refresh();
                };
            } else this.setupBLE();
        }

        setupBLE() {
            $('bleRefresh').onclick = () => this.request('refresh');
            $('bleDiscover').onclick = () => this.request('discover',{id:$('bleDevice').value});
            $('bleRead').onclick = () => {
                const entry = this.readable[$('bleReadable').selectedIndex];
                if (entry && !this.active && !this.blocked && !this.config.busy)
                    this.request('read',{id:$('bleDevice').value, ...entry});
            };
            $('bleReadable').onchange = () => {
                $('bleReadable').title = $('bleReadable').selectedOptions[0]?.title || '';
            };
            $('bleDevice').onchange = () => this.refresh();
            const labels = {service:'服务 UUID',notify:'通知特征 UUID',writable:'写入特征 UUID'};
            for (const key of bleKeys) {
                const id = 'ble' + key[0].toUpperCase() + key.slice(1);
                const row = make('div','ch-uuid');
                const label = make('label','',labels[key]);
                const input = this.inputs[key] = make('input','');
                input.id = id;
                input.placeholder = '16、32 或 128 位 UUID';
                input.spellcheck = false;
                input.maxLength = 48;
                input.value = nus(key);
                const select = make('select','');
                select.hidden = true;
                select.setAttribute('aria-label','选择已发现的' + labels[key]);
                select.onchange = () => {
                    if (!select.value) return;
                    input.value = select.value;
                    // 切换服务不能把另一个服务的特征带到连接请求中。
                    if (key === 'service') this.fillCharacteristics();
                    this.refresh();
                };
                input.oninput = () => this.refresh();
                label.append(input);
                row.append(label,select);
                $('bleUUIDs').append(row);
            }
            $('blePreset').onchange = () => {
                if ($('blePreset').value === 'nus') {
                    for (const key of bleKeys) this.inputs[key].value = nus(key);
                    this.refresh();
                } else this.inputs.service.select();
            };
        }

        get services() {
            return this.config.serviceDevice === $('bleDevice').value ? this.config.services || [] : [];
        }
        get characteristics() {
            const service = this.inputs.service.value.trim().toLowerCase();
            return this.services.find(s => s.uuid.toLowerCase() === service)?.characteristics || [];
        }
        fillCharacteristics() {
            const list = this.characteristics;
            this.inputs.notify.value = list.find(e => e.notify)?.uuid || '';
            this.inputs.writable.value = list.find(e => e.write)?.uuid || '';
        }
        bluetoothFields() {
            const cfg = this.config, device = $('bleDevice');
            const devices = cfg.devices || [];
            const key = JSON.stringify(devices);
            if (key !== this.deviceList) {
                this.deviceList = key;
                const chosen = device.value;
                device.replaceChildren(new Option(devices.length ? '选择设备' : '请刷新设备列表',''),
                    ...devices.map(d => new Option(d.name,d.id)));
                device.value = devices.some(d => d.id === chosen) ? chosen : cfg.device || '';
            }
            if (this.active && cfg.device) device.value = cfg.device;
            device.disabled = this.active || !!cfg.busy || this.blocked;
            $('bleRefresh').disabled = device.disabled;
            $('bleDiscover').disabled = device.disabled || !device.value;
            $('bleDiscover').textContent = cfg.busy ? '读取中…' : '发现服务';
            $('blePreset').disabled = device.disabled;
            const all = this.services, chars = this.characteristics;
            const readable = all.flatMap(s => s.characteristics.filter(c => c.read)
                .map(c => ({service:s.uuid,characteristic:c.uuid})));
            const readKey = JSON.stringify([device.value, readable]);
            if (this.readKey !== readKey) {
                this.readKey = readKey;
                this.readable = readable;
                $('bleReadable').replaceChildren(...readable.map(({service,characteristic},i) => {
                    const id = shortUuid(characteristic);
                    const label = (gattLabels[id] ? gattLabels[id] + ' · ' : '') + id + ' / ' + shortUuid(service);
                    const option = new Option(label,String(i));
                    option.title = '特征 ' + characteristic + ' / 服务 ' + service;
                    return option;
                }));
                $('bleReadable').onchange();
            }
            $('bleReadPanel').hidden = !readable.length || !!this.active;
            $('bleReadable').disabled = $('bleRead').disabled = !readable.length || device.disabled;
            const options = {service:all,notify:chars.filter(c => c.notify),writable:chars.filter(c => c.write)};
            for (const name of bleKeys) {
                const field = this.inputs[name], select = field.parentNode.nextElementSibling;
                field.disabled = select.disabled = device.disabled;
                field.title = field.value;
                select.hidden = !options[name].length;
                const list = options[name].map(c => c.uuid);
                if (select.dataset.key !== list.join(',')) {
                    select.dataset.key = list.join(',');
                    select.replaceChildren(new Option('从发现结果中选择',''),...list.map(x => new Option(x,x)));
                }
                select.value = list.includes(field.value) ? field.value : '';
            }
            $('blePreset').value = bleKeys.every(k => this.inputs[k].value.toLowerCase() === nus(k)) ? 'nus' : 'custom';
            $('bleNote').textContent = cfg.busy ? '正在查找蓝牙设备…' :
                !device.value ? '打开设备蓝牙后点击刷新。Windows 上请先在系统中配对。' :
                all.length ? '发现 ' + all.length + ' 个服务 · 当前服务有 ' + options.notify.length + ' 个通知特征、' +
                    options.writable.length + ' 个写入特征。' : '可发现服务后选择特征，也可手动输入 UUID。';
            this.connect.disabled = this.blocked || !!cfg.busy ||
                (!this.active && (!device.value || !bleKeys.every(k => this.inputs[k].value.trim())));
            return this.active ? device.selectedOptions[0]?.text || 'BLE' : '';
        }

        // 只在原生参数变化时同步控件，避免每秒更新吞吐量时打断编辑。
        update(state) {
            const cfg = this.name === 'ble' ? state.bluetooth : state.network?.[this.name];
            if (!cfg) return;
            const mine = viewName(state.source) === this.name;
            const active = !!state.active && mine;
            const blocked = !!state.replay || (!!state.active && !mine);
            const next = JSON.stringify([cfg,active,blocked,state.ready,state.source,state.replay]);
            if (next === this.fingerprint) return;
            this.fingerprint = next;
            const entering = active && !this.active;
            this.active = active;
            this.blocked = blocked;
            this.replay = !!state.replay;
            this.ready = active && !!state.ready && !blocked;
            if (mine && (active || !this.initialized || state.source !== this.lastSource)) this.source = state.source;
            this.lastSource = state.source;
            this.initialized = true;
            const controls = this.name === 'tcp' ?
                {tcpHost:'host',tcpPort:'port',tcpListen:'listen',tcpServerPort:'serverPort',tcpNoDelay:'noDelay',tcpKeepAlive:'keepAlive'} :
                this.name === 'udp' ? {udpBind:'bind',udpLocal:'local',udpPeer:'peer',udpPort:'port'} : {};
            for (const [id,key] of Object.entries(controls)) {
                if (cfg[key] === undefined || (!entering && cfg[key] === this.config[key])) continue;
                const field = $(id);
                if (field.type === 'checkbox') field.checked = cfg[key];
                else field.value = cfg[key] || '';
            }
            if (this.name === 'ble') {
                for (const key of bleKeys) {
                    if (cfg[key] && (entering || cfg[key] !== this.config[key])) this.inputs[key].value = cfg[key];
                }
            }
            this.config = cfg;
            if (entering) this.clear();
            this.refresh();
        }

        refresh() {
            const cfg = this.config, live = this.active, server = this.source === 'server';
            this.connect.classList.toggle('live', !!live);
            this.connect.textContent = live ? (server ? '停止监听' : this.name === 'udp' ? '关闭端口' : '断开连接') :
                labels[this.source];
            this.connect.disabled = !this.initialized || this.blocked;
            let target = '';
            this.pending = false;
            if (this.name === 'tcp') {
                for (const b of $('tcpMode').children) {
                    const current = this.source === b.dataset.role;
                    b.disabled = !!live;
                    b.classList.toggle('on', current);
                    b.setAttribute('aria-pressed',String(current));
                }
                $('tcpServer').hidden = $('tcpPeers').hidden = !server;
                $('tcpClient').hidden = $('tcpRoute').hidden = server;
                for (const el of this.root.querySelectorAll('aside input')) el.disabled = live || this.blocked;
                $('tcpRemote').textContent = cfg.remote || '—';
                $('tcpLocal').textContent = cfg.local || '—';
                if (server) this.peers();
                if (this.ready) target = cfg.remote || (server ?
                    (cfg.peers || []).filter(p => p.id === cfg.selected).map(addr).join('') : cfg.host + ':' + cfg.port);
            } else if (this.name === 'udp') {
                $('udpBind').disabled = $('udpLocal').disabled = live || this.blocked;
                $('udpPeer').disabled = $('udpPort').disabled = this.blocked;
                this.pending = live && ($('udpPeer').value.trim() !== cfg.peer || +$('udpPort').value !== cfg.port);
                $('udpApply').hidden = !this.pending;
                this.peers();
                if (this.ready) target = cfg.peer + ':' + cfg.port;
            } else target = this.bluetoothFields();
            this.status.textContent = this.replay ? '只读回放' : this.blocked ? '其他连接占用' :
                this.ready ? (server ? '监听中' : this.name === 'udp' ? '已绑定' : '已连接') :
                live ? (server ? '监听中' : '连接中') : cfg.busy ? '查询中' : '未连接';
            this.led.classList.toggle('live', this.ready || (server && live));
            const id = [this.source, target, cfg.selected, cfg.device].join('|');
            if (this.timer && (!this.ready || id !== this.route || this.pending)) this.stop();
            this.route = id;
            const dest = this.q('to');
            dest.textContent = this.pending ? '请应用新目标' : target || (server && live ? '等待选择客户端' : '');
            dest.title = dest.textContent;
            this.empty.querySelector('strong').textContent = this.replay ? '当前正在回放' :
                this.blocked ? '此窗口正在使用其他连接' :
                this.ready ? (this.name === 'ble' ? '等待蓝牙通知' : this.name === 'udp' ? '等待数据报' : '等待收发数据') :
                live ? (server ? '等待客户端接入' : '正在连接…') :
                ({tcp:'连接 TCP 服务器',server:'启动 TCP 服务端',udp:'绑定 UDP 端口',ble:'连接蓝牙设备'})[this.source];
            this.empty.querySelector('span').textContent = this.replay ? '退出回放后可以连接设备' :
                this.blocked ? '断开当前连接，或点击顶栏的＋新建一个窗口' :
                this.ready ? '收到和发出的数据会显示在这里' :
                live ? (server ? '在左侧选择发送目标' : '请稍候') :
                ({tcp:'在左侧填写远程主机和端口',server:'在左侧设置监听地址和端口',
                  udp:'设置本地与目标地址，绑定后即可收发',ble:'刷新蓝牙设备，选择服务和特征'})[this.source];
            this.validate();
        }

        peers() {
            const udp = this.name === 'udp';
            const list = $(udp ? 'udpSources' : 'tcpClients');
            const values = udp ? Array.from(this.recent.keys()) : (this.config.peers || []);
            $(udp ? 'udpNote' : 'tcpNote').hidden = !this.active || !values.length;
            const key = JSON.stringify([values, this.config.selected, this.active, this.config.peer,this.config.port]);
            if (key === this.peerKey) return;
            this.peerKey = key;
            $(udp ? 'udpSourceCount' : 'peerCount').textContent = values.length;
            list.replaceChildren();
            if (!values.length) list.append(make('div','ch-peer-empty',udp ? '收到数据报后，可点击来源地址切换回复目标。' : '暂时没有客户端连接。'));
            for (const entry of values) {
                const text = udp ? entry : addr(entry);
                const selected = this.active && (udp ? text === this.config.peer + ':' + this.config.port : this.config.selected === entry.id);
                const row = make('div', 'ch-peer' + (selected ? ' chosen' : ''));
                const button = make('button','quiet',text);
                button.setAttribute('aria-pressed',String(!!selected));
                button.title = (udp ? '设为回复目标 ' : '选择客户端 ') + text;
                button.disabled = !this.active;
                button.onclick = () => {
                    this.stop();
                    if (udp) this.target(...entry.split(':'));
                    else this.request('target',{id:entry.id});
                };
                row.append(button);
                if (!udp) row.append(iconButton('close','断开此客户端 ' + text, () => {
                    this.stop();
                    this.request('kick',{id:entry.id});
                }));
                list.append(row);
            }
        }

        target(peer, port) {
            if (!this.ready || this.name !== 'udp') return;
            if (!isIP(peer) || !isPort(port)) return this.toast('请填写有效 IPv4 地址和 1 至 65535 的端口',true);
            this.stop();
            $('udpPeer').value = peer;
            $('udpPort').value = port;
            this.refresh();
            this.request('target',{peer,port:+port});
        }

        toggle() {
            if (this.blocked || !this.initialized) return;
            if (this.active) {
                this.stop();
                return this.request('disconnect');
            }
            let config;
            if (this.name === 'tcp') {
                const server = this.source === 'server';
                const host = $(server ? 'tcpListen' : 'tcpHost').value.trim();
                const port = $(server ? 'tcpServerPort' : 'tcpPort').value;
                if (!host || /[\s/]/.test(host) || !isPort(port))
                    return this.toast('请检查地址和端口，端口范围为 1 至 65535',true);
                config = server ? {listen:host,serverPort:+port} : {host,port:+port};
                config.noDelay = $('tcpNoDelay').checked;
                config.keepAlive = $('tcpKeepAlive').checked;
            } else if (this.name === 'udp') {
                const bind = $('udpBind').value.trim(), peer = $('udpPeer').value.trim();
                const local = $('udpLocal').value, port = $('udpPort').value;
                if (!isIP(bind) || !isIP(peer) || !isPort(local) || !isPort(port))
                    return this.toast('请填写有效的本地和目标 IPv4 地址，端口范围为 1 至 65535',true);
                config = {bind,peer,local:+local,port:+port};
            } else {
                config = {device:$('bleDevice').value};
                for (const key of bleKeys) config[key] = this.inputs[key].value.trim();
                if (!config.device || !bleKeys.every(k => config[k])) return this.toast('请选择设备并填写服务和特征 UUID',true);
            }
            this.request('connect',{config});
        }

        validate() {
            const q = this.q, text = this.draft.value, format = q('format').value;
            const encoding = q('encoding').value, ending = q('ending').selectedIndex;
            const limit = this.name === 'ble' ? this.config.maxWrite || 512 : 32768;
            const raw = format === 'hex' || format === 'dec';
            const exact = raw || encoding === 'UTF-8' || encoding === 'ASCII' || /^[\x00-\x7f]*$/.test(text);
            let n = text.length, error = '';
            if (n > 32768*5) error = '内容过长';
            else if (text && format === 'hex') {
                const parts = text.split(/[\s,，]+/).filter(Boolean);
                if (!parts.length || parts.some(v => !/^(?:0x)?(?:[a-f0-9]{2})+$/i.test(v))) error = 'HEX 字节不完整';
                n = parts.reduce((sum,v)=>sum+v.replace(/^0x/i,'').length/2,0);
            } else if (text && format === 'dec') {
                const parts = text.split(/[\s,，]+/).filter(Boolean);
                if (!parts.length || parts.some(v => !/^\d+$/.test(v) || +v > 255)) error = '字节范围 0–255';
                n = parts.length;
            } else if (text) {
                if (encoding === 'UTF-8') n = enc.encode(text).length;
                if (encoding === 'ASCII' && /[^\x00-\x7f]/.test(text)) error = '含非 ASCII 字符';
                if (format === 'json') {
                    try { JSON.parse(text); } catch { error = 'JSON 格式无效'; }
                }
            }
            if (text) n += [0,1,1,2][ending];
            if (n > limit) error = '上限 ' + (limit === 32768 ? '32 KiB' : limit + ' B');
            q('bytes').textContent = error || (exact ? n + ' B' : text.length + ' 字符');
            q('bytes').classList.toggle('invalid',!!error);
            this.draft.setAttribute('aria-invalid',String(!!error));
            this.draft.placeholder = ({hex:'输入 HEX 字节',dec:'输入十进制字节',json:'输入 JSON',text:'输入内容'})[format] + wtKeys.label('，按 Ctrl + Enter 发送');
            const allowed = this.ready && !this.pending && text && !error && this.visible;
            q('send').disabled = !allowed || !!this.timer;
            q('start').disabled = !allowed && !this.timer;
            this.draft.readOnly = !!this.timer;
            for (const k of ['format','encoding','ending','interval','times']) q(k).disabled = !!this.timer;
            q('history').disabled = !!this.timer || !this.history.length;
            if (!allowed) return null;
            return {payload:text,format,encoding,ending};
        }

        restore(cmd) {
            if (this.timer) return this.toast('请先停止定时发送',true);
            this.draft.value = cmd.payload;
            this.q('format').value = cmd.format;
            this.q('encoding').value = cmd.encoding;
            this.q('ending').selectedIndex = cmd.ending;
            this.draft.focus();
            this.validate();
            this.render(true);
        }
        send() {
            const cmd = this.validate();
            if (!cmd || this.timer) return;
            this.history = [cmd,...this.history.filter(c => c.payload !== cmd.payload || c.format !== cmd.format ||
                c.encoding !== cmd.encoding || c.ending !== cmd.ending)].slice(0,20);
            this.q('history').replaceChildren(new Option('发送历史',''),
                ...this.history.map((c,i) => new Option(c.format.toUpperCase() + '  ' + c.payload.slice(0,60),String(i))));
            this.q('history').disabled = false;
            const dest = this.source === 'server' ? {id:this.config.selected} :
                this.name === 'udp' ? {peer:this.config.peer,port:this.config.port} : {};
            const invoke = () => this.request('send',{...cmd,...dest});
            invoke();
            return invoke;
        }

        repeat() {
            const q = this.q, interval = q('interval').value, times = q('times').value;
            if (!/^\d+$/.test(interval) || +interval < 100 || +interval > 60000 ||
                !/^\d+$/.test(times) || +times < 2 || +times > 1000)
                return this.toast('间隔为 100 至 60000 ms，次数为 2 至 1000 的整数',true);
            const send = this.send();
            if (!send) return;
            const route = this.route;
            let count = 1;
            q('running').textContent = '1 / ' + times;
            q('start').textContent = '停止';
            q('start').classList.add('live');
            this.timer = setInterval(() => {
                if (!this.visible || !this.ready || this.pending || route !== this.route ||
                    document.querySelector('dialog[open]')) return this.stop();
                send();
                q('running').textContent = ++count + ' / ' + times;
                if (count >= +times) this.stop(true);
            }, +interval);
            this.validate();
        }
        stop(done = false) {
            if (!this.timer) return;
            clearInterval(this.timer);
            this.timer = null;
            this.q('start').textContent = '开始定时';
            this.q('start').classList.remove('live');
            if (!done) this.q('running').textContent = '已停止';
            this.validate();
        }

        pause(freeze) {
            this.frozen = freeze ? this.items.slice() : null;
            this.waiting = 0;
            const button = this.q('freeze');
            button.classList.toggle('on',freeze);
            button.title = freeze ? '恢复显示' : '暂停显示，继续接收';
            button.setAttribute('aria-label',button.title);
            button.setAttribute('aria-pressed',String(freeze));
            setIcon(button.firstElementChild, freeze ? 'play' : 'pause');
            this.render(true);
        }
        clear() {
            this.stop();
            this.items = [];
            this.total = this.skipped = this.discarded = 0;
            this.counts = {RX:[0,0],TX:[0,0]};
            this.recent.clear();
            this.stats();
            this.pause(false);
            if (this.name === 'udp') this.peers();
        }
        stats() {
            this.counters.forEach((node,i) => {
                const [count,bytes] = this.counts[i ? 'TX' : 'RX'];
                node.querySelector('b').textContent = stats(bytes);
                node.querySelector('small').textContent = count + ' 条';
                node.title = bytes + ' B';
            });
        }

        append(packets, skipped) {
            this.skipped += skipped || 0;
            for (const packet of packets) {
                const {time,dir,peer,payload,size,source} = packet;
                if (dir !== 'RX' && dir !== 'TX') continue;
                const bytes = Uint8Array.from(atob(payload),c => c.charCodeAt(0));
                this.counts[dir][0]++;
                this.counts[dir][1] += size;
                if (dir === 'RX' && this.name === 'udp' && peer) {
                    this.recent.delete(peer);
                    this.recent = new Map([[peer,true],...this.recent]);
                    if (this.recent.size > 16) this.recent.delete(Array.from(this.recent.keys()).pop());
                }
                this.items.push({time,dir,source,peer:peer || '',size,bytes});
                this.total += bytes.length;
                if (this.frozen) this.waiting++;
            }
            while (this.items.length > 500 || this.total > 4 * 1024 * 1024) {
                this.total -= this.items.shift().bytes.length;
                this.discarded++;
            }
            this.stats();
            if (this.name === 'udp') this.peers();
            this.render();
        }

        display(packet) {
            const f = this.q('display').value, encoding = this.q('encoding').value;
            const key = f + encoding;
            if (packet.key === key) return packet.text;
            const b = packet.bytes;
            let text;
            if (f === 'hex') text = hex(b);
            else if (f === 'dec') text = b.join(' ');
            else {
                const decoder = new TextDecoder(encoding, {ignoreBOM:true});
                text = decoder.decode(b);
                if (f === 'auto' && /[\x00-\x08\x0b\x0c\x0e-\x1f\ufffd]/.test(text)) text = hex(b);
            }
            packet.key = key;
            packet.text = text;
            return text;
        }

        row(packet) {
            const row = make('div','ch-event'), meta = make('div','ch-row');
            const stamp = new Date(packet.time);
            const time = stamp.toTimeString().slice(0,8) + '.' + String(stamp.getMilliseconds()).padStart(3,'0');
            const text = this.display(packet);
            const name = packet.peer || (this.name === 'ble' ? (packet.dir === 'RX' ? '通知' : '写入') : names[this.name]);
            const label = make('span','ch-peer-label',name);
            label.title = name;
            const short = packet.bytes.length !== packet.size;
            meta.append(make('span','dir '+packet.dir,packet.dir),make('time','',time),label,make('div','spacer'),
                make('span','',short ? packet.bytes.length + ' / ' + packet.size + ' B' : packet.size + ' B'));
            if (this.name === 'udp' && packet.dir === 'RX' && packet.peer) {
                meta.append(iconButton('reply','设为回复目标 ' + name,() => {
                    if (!this.ready) return this.toast('请先绑定本地端口', true);
                    this.target(...packet.peer.split(':'));
                }));
            }
            const load = make('button','quiet','载入');
            load.title = short ? '内容已截断，无法完整载入' : '按原始字节载入 HEX 编辑器，不发送';
            load.disabled = short || !packet.size;
            load.onclick = () => this.restore({format:'hex',payload:hex(packet.bytes),encoding:this.q('encoding').value,ending:0});
            const pre = make('pre','',text);
            meta.append(load,iconButton('copy','复制显示内容',() => {
                const range = document.createRange();
                range.selectNodeContents(pre);
                const selection = window.getSelection();
                selection.removeAllRanges();
                selection.addRange(range);
                let ok = false;
                try { ok = document.execCommand('copy'); } catch {}
                this.toast(ok ? '已复制' : wtKeys.label('内容已选中，按 Ctrl+C 复制'));
                if (ok) selection.removeAllRanges();
            }));
            row.append(meta,pre);
            return row;
        }

        render(rebuild = false) {
            if (!this.visible) return;
            const q = this.q;
            const hints = [];
            if (this.frozen) hints.push('已暂停显示，新增 ' + this.waiting + ' 条');
            if (this.skipped) hints.push('预览跳过 ' + this.skipped + ' 条');
            if (this.discarded) hints.push('预览仅保留最近 ' + this.items.length + ' 条');
            q('notice').textContent = hints.join(' · ');
            q('notice').hidden = !hints.length;
            if (this.frozen && !rebuild) return;
            const items = this.frozen || this.items;
            const dir = q('direction').value, word = this.search.value.trim().toLowerCase();
            const filtered = items.filter(p => (!dir || p.dir === dir) &&
                (!word || p.peer.toLowerCase().includes(word) || this.display(p).toLowerCase().includes(word)));
            const previous = this.feed.scrollTop;
            if (rebuild) this.entries.replaceChildren();
            const keep = new Set(filtered);
            while (this.entries.firstChild && !keep.has(this.entries.firstChild.packet)) this.entries.firstChild.remove();
            const fragment = document.createDocumentFragment();
            for (let i = this.entries.childElementCount; i < filtered.length; ++i) {
                const node = this.row(filtered[i]);
                node.packet = filtered[i];
                fragment.append(node);
            }
            this.entries.append(fragment);
            q('count').textContent = filtered.length === items.length ? items.length : filtered.length + '/' + items.length;
            this.empty.hidden = filtered.length > 0;
            if (items.length && !filtered.length) {
                this.empty.querySelector('strong').textContent = '没有匹配的记录';
                this.empty.querySelector('span').textContent = '更换搜索词或收发方向';
            } else if (!items.length && this.initialized) this.refresh();
            this.feed.scrollTop = this.follow ? this.feed.scrollHeight : previous;
        }
    }

    window.ChannelViews = class ChannelViews {
        constructor(post, toast) {
            this.pages = new Map(Object.keys(names).map(name => [name,new Channel(name,post,toast)]));
            document.addEventListener('visibilitychange', () => { if (document.hidden) this.stop(); });
            window.addEventListener('pagehide', () => this.stop());
        }
        show(view) {
            const next = this.pages.get(view);
            if (this.current && this.current !== next) {
                this.current.stop();
                this.current.visible = false;
            }
            this.current = next;
            if (next) {
                next.visible = true;
                next.refresh();
                next.render(true);
            }
        }
        stop() { this.current?.stop(); }
        reset() {
            this.stop();
            // 工作台每次建立连接会重置公共终端。各独立页只在该协议重新连接或手动清空时重置。
            for (const page of this.pages.values()) if (page.active) page.clear();
        }
        update(s) {
            for (const page of this.pages.values()) page.update(s);
        }
        append({items,skipped}) {
            for (const page of this.pages.values()) {
                const packets = items.filter(item => viewName(item.source) === page.name);
                if (packets.length) page.append(packets,skipped);
            }
        }
    };
})();
