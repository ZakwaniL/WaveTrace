(() => {
    'use strict';
    const states = {idle:'未开始', listening:'等待连接', connecting:'正在连接', running:'测试中',
        resolving:'正在解析', ping:'正在探测', done:'已完成', stopped:'已停止', error:'未完成'};
    const groups = {
        mode:{self:'本机自测',client:'发起测试',listen:'监听'},
        direction:{upload:'上传',download:'下载',both:'双向'},
        test:{dns:'DNS',ping:'Ping',tcp:'TCP'}
    };
    const selector = (id, label) => `<div class="nl-field">${label}<div class="switch" role="group" aria-label="${label}" data-group="${id}">
        ${Object.entries(groups[id]).map(([key,text]) => `<button type="button" data-value="${key}">${text}</button>`).join('')}</div></div>`;
    const port = value => `<label>TCP 端口<input name="port" type="number" min="1" max="65535" required value="${value}"></label>`;
    const refresh = '<button class="icon" type="button" name="refresh" aria-label="刷新网卡" title="刷新网卡"><i data-icon="refresh"></i></button>';
    const numeric = n => Number.isFinite(n) ? n.toLocaleString('en-US', {maximumFractionDigits:2}) : '—';
    const time = n => n >= 0 ? (n < .01 ? '<0.01' : numeric(n)) + ' ms' : '—';
    const bytes = n => n >= 1e9 ? numeric(n/1e9)+' GB' : n >= 1e6 ? numeric(n/1e6)+' MB' : n >= 1e3 ? numeric(n/1e3)+' kB' : n+' B';

    class NetworkPage {
        constructor(id, title, post, toast, fields, report) {
            this.root = document.getElementById(id);
            this.q = selector => this.root.querySelector(selector);
            this.send = (action, params = {}) => post(id, {...params,action});
            this.toast = toast;
            this.data = {};
            this.selected = {};
            this.root.innerHTML = `<div class="panel nl-shell">
                <div class="bar"><h2><i data-icon="${id}"></i>${title}</h2><span class="tag nl-state" role="status"></span>
                    <div class="spacer"></div><button class="quiet nl-clear"><i data-icon="trash"></i>清空结果</button></div>
                <div class="nl-body"><div class="nl-controls">
                    ${fields}
                    <p class="nl-hint"></p>
                    <p class="nl-error" role="alert"></p>
                    <button class="primary nl-start"></button>
                </div><div class="nl-report">${report}</div></div>
            </div>`;
            this.root.querySelectorAll('[data-icon]').forEach(el => window.setIcon(el, el.dataset.icon));
            this.root.querySelectorAll('[data-value]').forEach(button => {
                button.onclick = () => {
                    this.pick(button.parentElement.dataset.group, button.dataset.value);
                    this.renderControls();
                };
            });
            this.q('.nl-controls').onkeydown = event => {
                if (event.key === 'Enter' && event.target.tagName === 'INPUT' && !event.isComposing)
                    this.q('.nl-start').click();
            };
            this.q('.nl-clear').onclick = () => this.send('clear');
            this.q('[name=refresh]').onclick = () => this.send('refresh');
            this.q('.nl-start').onclick = () => {
                if (this.data.running) return this.send('stop');
                for (const input of this.root.querySelectorAll('.nl-controls input')) {
                    if (!input.closest('[hidden]') && !input.reportValidity()) return;
                }
                this.send('start', this.params());
            };
        }
        text(selector, text) { this.q(selector).textContent = text; }
        pick(group, value) {
            if (!groups[group][value]) return;
            this.selected[group] = value;
            const node = this.q('[data-group='+group+']');
            [...node.children].forEach(button => {
                const active = button.dataset.value === value;
                button.classList.toggle('on', active);
                button.setAttribute('aria-pressed', String(active));
            });
        }
        enter() { this.send('refresh'); }
        settings() { return {...this.params(), running:!!this.data.running, state:this.data.state || 'idle'}; }
        receive(msg) {
            if (msg.ok === false) {
                this.text('.nl-error', msg.error || '请求失败');
                return;
            }
            const started = msg.running && !this.data.running;
            this.data = msg;
            const cards = JSON.stringify(msg.interfaces || []);
            if (this.cards !== cards) {
                this.cards = cards;
                this.updateCards(msg.interfaces || []);
            }
            if (started) this.load(msg);
            this.text('.nl-state', states[msg.state] || states.idle);
            this.q('.nl-state').classList.toggle('live', !!msg.running);
            this.text('.nl-error', msg.error || '');
            this.q('.nl-clear').disabled = msg.running || msg.state === 'idle';
            this.root.querySelectorAll('.nl-controls :is(input,select,button:not(.nl-start))').forEach(n => {
                n.disabled = !!msg.running;
            });
            this.renderControls();
            this.render(msg);
        }
        action(label) {
            const button = this.q('.nl-start');
            button.classList.toggle('primary', !this.data.running);
            button.textContent = this.data.running ? '停止' : label;
        }
    }

    const speedBlock = (side, text) => `<div class="nl-${side}">
        <span class="nl-legend">${text} <span class="nl-rate-title"></span></span>
        <div><strong>—</strong> Mbps</div>
        <small>峰值 <b>—</b> Mbps</small>
    </div>`;
    window.BandwidthPage = class extends NetworkPage {
        constructor(post, toast) {
            super('bandwidth', '带宽测试', post, toast, `
                ${selector('mode','测试方式')}
                <div class="nl-address">
                    <label>对端 IPv4<input name="host" value="127.0.0.1" maxlength="15" required spellcheck="false"></label>
                    <div class="nl-field">监听地址<div><select name="bind" aria-label="监听地址"><option>127.0.0.1</option></select>${refresh}</div></div>
                    ${port(47631)}
                </div>
                ${selector('direction','传输方向')}
                <label>时长（1–30 秒）<input name="seconds" value="5" type="number" required min="1" max="30"></label>`,
                `<div class="nl-row"><h3>TCP 吞吐量</h3><span class="nl-time"></span></div>
                <div class="nl-rates">${speedBlock('up','上传')}${speedBlock('down','下载')}</div>
                <div class="nl-chart">
                    <small></small><div class="nl-grid">
                    <svg viewBox="0 0 1000 200" preserveAspectRatio="none" role="img" aria-label="上传与下载速率随时间的变化">
                    <polyline class="nl-up"/><polyline class="nl-down"/></svg><span></span></div>
                    <div class="nl-row"><span>0 s</span><span class="nl-limit"></span></div>
                </div>
                <div class="nl-summary"><div>已上传 <b class="nl-up-total">—</b></div><div>已下载 <b class="nl-down-total">—</b></div></div>
                <p class="nl-caption"></p>`);
            this.pick('mode','self');
            this.pick('direction','both');
            this.receive({state:'idle'});
            this.q('[name=seconds]').oninput = () => {
                if (!this.data.elapsedMs) this.render(this.data);
            };
        }
        params() {
            const {mode,direction} = this.selected;
            const q = {mode};
            if (mode !== 'self') {
                q.host = this.q(mode === 'listen' ? '[name=bind]' : '[name=host]').value.trim();
                q.port = Number(this.q('[name=port]').value);
            }
            if (mode !== 'listen') {
                q.direction = direction;
                q.seconds = Number(this.q('[name=seconds]').value);
            }
            return q;
        }
        updateCards(cards) {
            const bind = this.q('[name=bind]'), previous = bind.value;
            const ips = new Set(['127.0.0.1']);
            cards.forEach(card => card.addresses.forEach(item => { if (item.localV4) ips.add(item.ip); }));
            bind.replaceChildren(...Array.from(ips, ip => new Option(ip,ip)));
            if (ips.has(previous)) bind.value = previous;
        }
        load(msg) {
            this.pick('mode',msg.mode);
            if (msg.mode !== 'self') {
                this.q(msg.mode === 'listen' ? '[name=bind]' : '[name=host]').value = msg.host;
                this.q('[name=port]').value = msg.port;
            }
            if (msg.mode !== 'listen') {
                this.pick('direction',msg.direction);
                this.q('[name=seconds]').value = msg.seconds;
            }
        }
        renderControls() {
            const {mode} = this.selected;
            this.q('.nl-address').hidden = mode === 'self';
            this.q('[name=host]').parentElement.hidden = mode !== 'client';
            this.q('[name=bind]').closest('.nl-field').hidden = mode !== 'listen';
            this.q('[data-group=direction]').parentElement.hidden = mode === 'listen';
            this.q('[name=seconds]').parentElement.hidden = mode === 'listen';
            this.text('.nl-hint', {
                self:'在本机建立一对 TCP 连接，测量回环吞吐量。结果不代表外部网络带宽。',
                client:'先在另一台设备的 WaveTrace 中开启监听，填入其局域网地址和端口。',
                listen:'仅在可信局域网使用。接收一次测试，等待两分钟后自动关闭。方向和时长由发起端决定。'
            }[mode]);
            this.action(mode === 'listen' ? '开始监听' : '开始测试');
        }
        render(m) {
            const samples = m.samples || [], active = !!m.elapsedMs;
            const duration = active || m.running ? m.seconds : Number(this.q('[name=seconds]').value);
            const live = m.running && m.state === 'running';
            const waiting = m.mode === 'listen' && (m.state === 'listening' || m.state === 'connecting');
            this.text('.nl-time', waiting ? m.host + ':' + m.port : active ? numeric(m.elapsedMs / 1000)+' s' : '');
            this.text('.nl-limit', waiting || duration < 1 || duration > 30 ? '' : duration + ' s');
            for (const side of ['up','down']) {
                const usable = active && m.direction !== (side === 'up' ? 'download' : 'upload');
                const cls = '.nl-' + side;
                const suffix = side === 'up' ? 'Up' : 'Down';
                this.text(cls + ' .nl-rate-title', live ? '实时' : '平均');
                this.text(cls + ' strong', usable ? numeric(live ? m[side + 'Mbps'] : m['avg' + suffix]) : '—');
                this.text(cls + ' b', usable ? numeric(m['peak' + suffix]) : '—');
                this.text(cls + '-total', usable ? bytes(m[side+'Bytes']) : '—');
            }
            const max = Math.max(1, Math.ceil(Math.max(m.peakUp || 0, m.peakDown || 0) * 1.1));
            const limit = Math.max(1, duration*1000, m.elapsedMs || 0);
            this.text('.nl-chart small', active ? numeric(max) + ' Mbps' : '');
            this.text('.nl-grid span', samples.length ? '' : waiting ? '等待发起端连接' : m.running ? '正在准备测试' : '开始测试后显示速率曲线');
            ['up','down'].forEach((side,i) => {
                const points = samples.map(row => (1000*row[0]/limit).toFixed(1)+','+(200-200*row[i+1]/max).toFixed(1));
                this.q('polyline.nl-'+side).setAttribute('points', m.direction === (i ? 'upload' : 'download') ? '' : points.join(' '));
            });
            const endpoint = m.mode === 'self' ? '本机自测' : (m.peer || m.host || '');
            this.text('.nl-caption', active ? endpoint + ' · ' + groups.direction[m.direction] + ' · 以发起端为准'
                : '统计 TCP 有效数据量，上传和下载均以发起端为准。');
        }
    };

    window.NetdiagPage = class extends NetworkPage {
        constructor(post, toast) {
            super('netdiag', '网络诊断', post, toast, `
                ${selector('test','诊断项目')}
                <label>主机名或 IP<input name="host" maxlength="253" value="localhost" required spellcheck="false"></label>
                ${port(1883)}`,
                `<div class="nl-row"><h3>本机网卡</h3><select name="nic" aria-label="本机网卡"></select>${refresh}</div>
                <div class="nl-info"></div>
                <div class="nl-row nl-sub"><h3>诊断结果</h3><span class="nl-time"></span></div>
                <div class="nl-result"></div>`);
            this.pick('test','dns');
            this.q('[name=nic]').onchange = () => this.showCard();
            this.receive({state:'idle'});
        }
        params() {
            const {test} = this.selected;
            const q = {test,host:this.q('[name=host]').value.trim()};
            if (test === 'tcp') q.port = Number(this.q('[name=port]').value);
            return q;
        }
        settings() { return {...super.settings(),interfaceIndex:Number(this.q('[name=nic]').value)}; }
        load(msg) {
            this.pick('test',msg.test);
            this.q('[name=host]').value = msg.host;
            if (msg.test === 'tcp') this.q('[name=port]').value = msg.port;
        }
        renderControls() {
            const {test} = this.selected;
            this.q('[name=port]').parentElement.hidden = test !== 'tcp';
            this.text('.nl-hint', {
                dns:'使用系统解析器查询单个主机名，显示 IPv4、IPv6 地址和耗时。结果可能来自本机缓存。',
                ping:'向一个 IPv4 地址发送 4 次 ICMP 请求。目标禁用 ICMP 时可能没有回应。',
                tcp:'向指定主机的一个端口建立 TCP 连接，测量建连耗时后断开。不会发送业务数据。'
            }[test]);
            this.action({dns:'开始解析',ping:'开始 Ping',tcp:'测试连接'}[test]);
        }
        updateCards(cards) {
            const node = this.q('[name=nic]'), old = node.value;
            const sorted = [...cards].sort((a,b) => Number(a.loopback)-Number(b.loopback));
            node.replaceChildren(...sorted.map(c => new Option(c.name,c.index)));
            if (cards.some(c => String(c.index) === old)) node.value = old;
            this.showCard();
        }
        rows(selector, pairs) {
            const list = document.createElement('dl');
            for (const [key, value] of pairs) {
                const dt = document.createElement('dt'), dd = document.createElement('dd');
                dt.textContent = key;
                dd.textContent = value;
                list.append(dt,dd);
            }
            this.q(selector).replaceChildren(list);
        }
        showCard() {
            const nic = this.q('[name=nic]');
            const card = this.data.interfaces?.find(c => String(c.index) === nic.value);
            nic.title = card?.name || '';
            if (!card) return this.text('.nl-info','未发现活动网卡');
            const rows = [];
            for (const a of card.addresses) {
                if (a.ip.includes(':')) rows.push(['IPv6', a.ip + (a.prefix >= 0 ? '/' + a.prefix : '')]);
                else {
                    rows.push(['IPv4',a.ip]);
                    if (a.mask) rows.push(['子网掩码',a.mask]);
                }
            }
            if (card.mac) rows.push(['MAC',card.mac]);
            if (card.mtu > 0) rows.push(['MTU',card.mtu + ' B']);
            this.rows('.nl-info',rows);
        }
        render(m) {
            this.text('.nl-time', m.elapsedMs > 0 ? '总耗时 ' + time(m.elapsedMs) : '');
            if (!m.test || m.state === 'idle') return this.text('.nl-result','选择诊断项目并输入目标主机');
            const pairs = [[groups.test[m.test],m.host + (m.test === 'tcp' ? '  ·  端口 ' + m.port : '')]];
            if (m.dnsMs >= 0) pairs.push(['解析耗时',time(m.dnsMs)]);
            if (m.test === 'dns') {
                for (const ip of m.addresses || []) pairs.push([ip.includes(':') ? 'IPv6' : 'IPv4',ip]);
                if (m.dnsMs < 0 && m.target) pairs.push(['说明','已输入 IP，跳过主机名解析']);
            } else if (m.target) pairs.push(['目标地址',m.target]);
            if (m.test === 'tcp' && m.tcpMs >= 0) pairs.push([m.state === 'done' ? '已连接' : '连接失败',time(m.tcpMs)]);
            if (m.pings?.length) {
                const ok = m.pings.filter(entry => entry.ok);
                const rate = 100*(1-ok.length/m.pings.length);
                pairs.push(['往返耗时',m.pings.map(p => p.ok ? (p.less ? '<' : '')+time(p.ms) : '无响应').join('  ·  ')]);
                pairs.push(['丢包率', numeric(rate)+'%  ·  收到 '+ok.length+' / '+m.pings.length]);
            }
            this.rows('.nl-result',pairs);
        }
    };
})();
