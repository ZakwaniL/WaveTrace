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

    window.MqttView = class MqttView {
        constructor(post, toast) {
            this.request = (action, values) => post('mqtt', {action, ...values});
            this.toast = toast;
            this.items = [];
            this.filter = '';
            this.follow = true;
            $('mqConnect').onclick = () => this.connected ? post('disconnect') : this.setup();
            $('mqEdit').onclick = () => this.setup();
            for (const id of ['mqSetup','mqSubscription']) {
                $(id).querySelector('button[type=button]').onclick = () => $(id).close();
            }
            $('mqSetup').onclose = () => { $('mqPassword').value = ''; };
            $('mqTLS').onchange = () => {
                const port = $('mqPort');
                if (['1883','8883'].includes(port.value)) port.value = $('mqTLS').value === 'tls' ? 8883 : 1883;
            };
            $('mqForm').onsubmit = e => {
                e.preventDefault();
                const config = {
                    broker:$('mqHost').value.trim(), port:Number($('mqPort').value),
                    username:$('mqUser').value, password:$('mqPassword').value,
                    tls:$('mqTLS').value === 'tls', clientId:$('mqClient').value,
                    keepAlive:Number($('mqKeep').value), version:$('mqProtocol').value,
                    topic:$('mqTopic').value, qos:Number($('mqQos').value)
                };
                if (!config.broker || /[\s/]/.test(config.broker)) return toast('请输入主机名或 IP 地址，不含协议前缀', true);
                if (/[+#]/.test(config.topic)) return toast('发布主题不能含有通配符', true);
                $('mqPassword').value = '';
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
                this.request('publish', {topic:$('mqTopic').value, qos:+$('mqQos').value,
                    format:$('mqFormat').value, payload:$('mqPayload').value, retain:$('mqRetain').checked});
            };
            $('mqPayload').onkeydown = e => {
                if (!e.ctrlKey || e.key !== 'Enter' || e.isComposing) return;
                e.preventDefault();
                if (!e.repeat) $('mqPublish').click();
            };
        }

        setup() {
            const m = this.settings;
            if (!m || this.connected || this.blocked) return;
            $('mqHost').value = m.broker;
            $('mqPort').value = m.port;
            $('mqClient').value = m.clientId;
            $('mqTLS').value = m.tls ? 'tls' : 'tcp';
            $('mqProtocol').value = m.version;
            $('mqKeep').value = m.keepAlive;
            $('mqUser').value = m.username;
            $('mqSetup').showModal();
            $('mqHost').focus();
        }

        update(s) {
            const m = s.mqtt;
            if (!m) return;
            const connected = !!(s.active && s.source === 'mqtt');
            const blocked = !!(s.replay || (s.active && !connected));
            const status = s.replay ? '只读回放' : blocked ? '其他数据源使用中' :
                !connected ? '未连接' : s.ready ? '已连接' : '连接中';
            const signature = JSON.stringify([status, m]);
            if (signature === this.signature) return;
            this.signature = signature;
            this.connected = connected;
            this.ready = connected && s.ready && !blocked;
            this.blocked = blocked;
            $('mqConnect').textContent = connected ? '断开连接' : '配置并连接';
            $('mqConnect').classList.toggle('live', connected);
            $('mqAdd').disabled = blocked || (connected && !this.ready);
            $('mqEdit').disabled = blocked || connected;
            $('mqConnect').disabled = blocked;
            $('mqStatus').textContent = status;
            $('mqStatus').previousElementSibling.classList.toggle('live', this.ready);
            $('mqAddress').textContent = m.broker + ':' + m.port;
            $('mqAddress').title = $('mqAddress').textContent;
            $('mqVersion').textContent = (m.tls ? 'TLS · ' : '') + m.version;
            $('mqId').textContent = m.effectiveClientId || m.clientId || '自动生成 Client ID';
            $('mqId').title = $('mqId').textContent;
            if (!this.settings || this.settings.topic !== m.topic) $('mqTopic').value = m.topic;
            if (!this.settings || this.settings.qos !== m.qos) $('mqQos').value = m.qos;
            if (!this.ready) $('mqRetain').checked = false;
            this.settings = m;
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
            const raw = format === 'hex' ? input.replace(/0x/gi,'').replace(/[\s,]/g,'') : '';
            let error = '';
            const count = format === 'hex' ? raw.length / 2 : new TextEncoder().encode(input).length;
            if (format === 'hex' && (/[^a-f0-9]/i.test(raw) || count % 1)) error = 'HEX 字节不完整';
            if (format === 'json' && input) {
                try { JSON.parse(input); } catch { error = 'JSON 格式无效'; }
            }
            if (count > 32768 || (format === 'hex' && input.length > 163840)) error = '超过发送上限';
            if (/[+#]/.test(topic)) error = '发布主题不能含通配符';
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
