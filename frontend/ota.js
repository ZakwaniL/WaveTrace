// OTA 模拟服务器只分发固件，设备端自行下载、校验和安装。
(() => {
    'use strict';
    const $ = id => document.getElementById('ota' + id);
    const bytes = value => {
        const size = Number(value) || 0;
        if (size < 1024) return size + ' B';
        const scale = Math.min(3, Math.floor(Math.log(size) / Math.log(1024)));
        return (size / 1024 ** scale).toFixed(scale === 1 ? 1 : 2) + ' ' + ['B','KiB','MiB','GiB'][scale];
    };
    const endpoint = (id, label) => `
        <div class="ota-endpoint">
            <label for="ota${id}">${label}</label>
            <input id="ota${id}" readonly spellcheck="false" placeholder="启动后生成">
            <button id="otaCopy${id}" class="icon" disabled aria-label="复制${label}" title="复制${label}">
                <i data-icon="copy"></i>
            </button>
        </div>`;

    window.OtaPage = class OtaPage {
        constructor(post, toast) {
            this.post = post;
            this.toast = toast;
            this.state = {};
            this.root = document.getElementById('ota');
            this.root.innerHTML = `
                <section class="ota-side">
                    <h2><i data-icon="chip"></i>固件设置</h2>
                    <div class="ota-fields">
                        <button id="otaChoose"><i data-icon="folder"></i><span id="otaName">选择固件文件</span></button>
                        <div id="otaSize">本地文件，最大 4 GiB</div>
                        <div class="ota-pair">
                            <label>设备型号<input id="otaModel" maxlength="64" spellcheck="false" autocomplete="off" required></label>
                            <label>固件版本<input id="otaVersion" maxlength="64" spellcheck="false" autocomplete="off" required></label>
                        </div>
                        <div class="ota-row">
                            <label for="otaHost">监听地址</label>
                            <button id="otaRefresh" class="icon" title="刷新网卡" aria-label="刷新网卡"><i data-icon="refresh"></i></button>
                        </div>
                        <select id="otaHost"><option value="127.0.0.1">127.0.0.1 · 仅本机</option></select>
                        <div class="ota-pair">
                            <label>TCP 端口<input id="otaPort" type="number" min="0" max="65535" value="8088" title="0 表示自动分配端口"></label>
                            <label title="每个连接的下载速度，0 表示不限速">限速 (KiB/s)<input id="otaRate" type="number" min="0" max="1048576" placeholder="不限速"></label>
                        </div>
                        <label class="ota-fault" title="清单仍可读取，下载固件时返回 HTTP 503">模拟下载失败 (503)<input id="otaFault" type="checkbox" role="switch"></label>
                        <p id="otaHint"></p>
                    </div>
                    <button id="otaRun" class="primary"><i data-icon="play"></i><span>启动服务器</span></button>
                </section>
                <section class="ota-view">
                    <div class="ota-row">
                        <h2>OTA 升级模拟服务器</h2>
                        <span id="otaState" role="status">未启动</span>
                    </div>
                    <div class="ota-links">
                        ${endpoint('Manifest','升级清单')}
                        ${endpoint('Firmware','固件下载')}
                        ${endpoint('Hash','SHA-256')}
                    </div>
                    <div class="ota-stats">
                        <div>请求总数<strong id="otaRequests">0</strong></div>
                        <div>下载中<strong id="otaActive">0</strong></div>
                        <div title="完整发送的固件响应次数，分段请求单独计数">完成下载<strong id="otaDownloads">0</strong></div>
                        <div>已发送<strong id="otaSent">0 B</strong></div>
                    </div>
                    <div class="ota-row ota-tabs">
                        <div class="switch">
                            <button id="otaLogTab" class="on" aria-pressed="true">请求日志</button>
                            <button id="otaJsonTab" aria-pressed="false">清单预览</button>
                        </div>
                        <button id="otaClear" class="icon" title="清空请求日志" aria-label="清空请求日志" disabled><i data-icon="trash"></i></button>
                    </div>
                    <div id="otaOutput">
                        <div id="otaEmpty"><i data-icon="net"></i><strong>暂无请求</strong><span></span></div>
                        <div id="otaLog" hidden></div>
                        <pre id="otaJson" hidden></pre>
                    </div>
                </section>`;
            this.root.querySelectorAll('[data-icon]').forEach(n => setIcon(n, n.dataset.icon));
            $('Refresh').onclick = () => this.enter();
            $('Choose').onclick = () => this.post('ota', {action:'choose'});
            $('Clear').onclick = () => this.post('ota', {action:'clear'});
            $('Run').onclick = () => this.run();
            $('Host').onchange = () => this.hint();
            $('LogTab').onclick = () => this.show(false);
            $('JsonTab').onclick = () => this.show(true);
            for (const name of ['Manifest','Firmware','Hash']) {
                $('Copy' + name).onclick = () => {
                    const input = $(name);
                    input.focus();
                    input.select();
                    let ok = false;
                    try { ok = document.execCommand('copy'); } catch {}
                    this.toast(ok ? '已复制' : wtKeys.label('内容已选中，按 Ctrl+C 复制'));
                };
            }
            this.hint();
            this.draw();
        }
        enter() {
            this.post('ota', {action:'status'});
        }
        settings() {
            return {host:$('Host').value, port:Number($('Port').value), model:$('Model').value.trim(),
                version:$('Version').value.trim(), limitKbps:Number($('Rate').value),
                simulate503:$('Fault').checked, running:!!this.state.running,
                preparing:!!this.state.preparing, fileSelected:!!this.state.fileName};
        }
        hint() {
            const local = $('Host').value.startsWith('127.');
            $('Hint').textContent = local ? '仅本机可访问。连接开发板时，请选择同网段的私有或链路本地地址。'
                : 'HTTP 明文传输，网络中的其他设备可下载固件。请仅在可信网络中使用。';
            $('Hint').classList.toggle('lan', !local);
        }
        run() {
            if (this.state.running || this.state.preparing) return this.post('ota', {action:'stop'});
            if (!this.state.fileName) {
                $('Choose').focus();
                return this.toast('请先选择固件文件', true);
            }
            for (const key of ['Model','Version','Port','Rate']) {
                const field = $(key);
                if (!field.validity.valid || (key !== 'Rate' && !field.value.trim())) {
                    field.focus();
                    return this.toast({Model:'请填写设备型号', Version:'请填写固件版本',
                        Port:'端口应为 0 至 65535 的整数', Rate:'限速应为 0 至 1048576 KiB/s 的整数'}[key], true);
                }
            }
            const {host, port, model, version, limitKbps, simulate503} = this.settings();
            this.post('ota', {action:'start', host, port, model, version, limitKbps, simulate503});
        }
        receive(msg) {
            const {running, preparing, fileName, size, error} = msg;
            const busy = running || preparing;
            const previous = this.state;
            this.state = msg;
            if (error && error !== previous.error) this.toast(error, true);
            if (msg.addresses || (busy && $('Host').value !== msg.host)) {
                const preferred = busy ? msg.host : $('Host').value;
                const addresses = msg.addresses || Array.from($('Host').options, n => n.value);
                const ips = [...new Set(['127.0.0.1', ...addresses, ...(busy ? [msg.host] : [])])];
                $('Host').replaceChildren(...ips.map(ip => new Option(ip + (ip.startsWith('127.') ? ' · 仅本机' :
                    ip.startsWith('169.254.') ? ' · 链路本地' : ' · 局域网'), ip)));
                if (ips.includes(preferred)) $('Host').value = preferred;
                this.hint();
            }
            if (busy && (!previous.running || msg.port !== previous.port)) {
                $('Model').value = msg.model;
                $('Version').value = msg.version;
                $('Port').value = msg.port;
                $('Rate').value = msg.limitKbps || '';
                $('Fault').checked = msg.simulate503;
            }
            for (const key of ['Choose','Model','Version','Refresh','Host','Port','Rate','Fault'])
                $(key).disabled = !!busy;
            $('Name').textContent = fileName || '选择固件文件';
            $('Choose').title = fileName || '打开本地固件文件';
            $('Size').textContent = fileName ? bytes(size) + ' · ' + size.toLocaleString() + ' 字节' : '本地文件，最大 4 GiB';
            const label = running ? '停止服务器' : preparing ? '取消准备' : '启动服务器';
            if ($('Run').lastElementChild.textContent !== label) {
                $('Run').lastElementChild.textContent = label;
                setIcon($('Run').firstElementChild, busy ? 'stop' : 'play');
                $('Run').classList.toggle('live', !!busy);
            }
            $('State').textContent = running ? (msg.simulate503 ? '运行中 · 模拟 503' : '运行中') :
                preparing ? '校验中 ' + Math.floor(100 * msg.preparedBytes / size) + '%' : '未启动';
            $('State').classList.toggle('live', !!running && !msg.simulate503);
            $('State').classList.toggle('warn', !!running && msg.simulate503);
            const values = {Manifest:msg.manifestUrl, Firmware:msg.firmwareUrl, Hash:msg.sha256};
            for (const [key, value] of Object.entries(values)) {
                if ($(key).value !== (value || '')) $(key).value = value || '';
                $(key).title = value || '';
                $('Copy' + key).disabled = !value;
            }
            $('Requests').textContent = msg.requests || 0;
            $('Active').textContent = msg.active || 0;
            $('Downloads').textContent = msg.downloads || 0;
            $('Sent').textContent = bytes(msg.bytesSent);
            $('Sent').title = (msg.bytesSent || 0).toLocaleString() + ' 字节';
            if (msg.logRevision !== previous.logRevision || msg.requests !== previous.requests || msg.log?.length !== previous.log?.length ||
                msg.running !== previous.running || msg.preparing !== previous.preparing || msg.error !== previous.error)
                this.draw();
        }
        show(json) {
            this.json = json;
            for (const [id, selected] of [['JsonTab', json], ['LogTab', !json]]) {
                $(id).setAttribute('aria-pressed', String(selected));
                $(id).classList.toggle('on', selected);
            }
            $('Clear').hidden = json;
            this.draw();
        }
        draw() {
            const {running, preparing, log = [], version, model, size, sha256, firmwareUrl, error} = this.state;
            $('Clear').disabled = !log.length;
            $('Log').hidden = this.json || !log.length;
            $('Json').hidden = !this.json || !running;
            $('Empty').hidden = !$('Log').hidden || !$('Json').hidden;
            if (!$('Empty').hidden) {
                $('Empty').querySelector('strong').textContent = error ? '操作未完成' :
                    preparing ? '正在生成固件副本' : this.json ? '暂无清单' : '暂无请求';
                $('Empty').querySelector('span').textContent = error || (preparing ? '完成 SHA-256 校验后自动开始监听' :
                    this.json ? '启动后可查看设备将收到的 JSON 内容' :
                    running ? '设备请求升级清单或下载固件后，记录会显示在这里' : '选择固件并启动服务器后，设备即可请求升级清单');
            }
            if (!$('Json').hidden) $('Json').textContent = JSON.stringify({model,version,size,sha256,url:firmwareUrl},null,2);
            if (!$('Log').hidden) {
                const rows = log.map(item => {
                    const row = document.createElement('div');
                    row.className = 'ota-request';
                    row.classList.toggle('failed', item.code >= 400 || !!item.interrupted);
                    row.title = item.code === 206 ? '起始偏移 ' + item.offset + ' 字节' : item.path;
                    const status = item.interrupted ? '中断' : item.code;
                    const amount = item.pending ? '传输中' : item.length == null ? '—' : bytes(item.length);
                    for (const value of [item.time, item.peer, [item.method, item.path].filter(Boolean).join(' '), status, amount]) {
                        const cell = document.createElement('span');
                        cell.textContent = value;
                        row.append(cell);
                    }
                    if (item.interrupted) {
                        const reason = document.createElement('small');
                        reason.textContent = (item.code ? 'HTTP ' + item.code + ' · ' : '') + item.reason;
                        row.title = reason.textContent;
                        row.append(reason);
                    }
                    return row;
                });
                $('Log').replaceChildren(...rows);
            }
        }
    };
})();
