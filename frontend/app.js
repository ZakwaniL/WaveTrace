// 工作台只接收白名单消息。界面不打开端口，也不把设备文本作为 HTML 执行。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const api = window.chrome.webview;
    const post = (type, props = {}) => api.postMessage({type, ...props});
    const all = selector => [...document.querySelectorAll(selector)];
    const text = (id, value) => { if ($(id).textContent !== value) $(id).textContent = value; };
    const size = bytes => bytes < 1024 ? bytes + ' B' :
        bytes < 1048576 ? (bytes / 1024).toFixed(1) + ' KB' : (bytes / 1048576).toFixed(2) + ' MB';
    const dialog = $('connection');
    const modes = {
        auto: '自动解析', text: '文本遥测', template: '文本模板', justfloat: 'JustFloat',
        power: '电源监测板', binary: '自定义二进制', 'modbus-rtu': 'Modbus RTU',
        'modbus-ascii': 'Modbus ASCII', 'modbus-tcp': 'Modbus TCP'
    };

    let state = {}, toastTimer, dropped = 0, lastOrientation = 0;
    function toast(message, error = false) {
        const node = $('toast');
        const current = document.querySelector("dialog[open]");
        if (current) current.append(node);
        else document.body.append(node);
        node.textContent = message;
        node.classList.toggle('error', error);
        node.hidden = false;
        clearTimeout(toastTimer);
        toastTimer = setTimeout(() => { node.hidden = true; }, 3300);
    }

    // 单独视图的第一次点击不能立即移走第二次点击的目标。双击仍可查看详情或恢复实时。
    let linkedTimer;
    const cancelLink = () => clearTimeout(linkedTimer);
    function linked(views, select) {
        return id => {
            cancelLink();
            if (views.includes($('panels').dataset.screen))
                linkedTimer = setTimeout(() => select(id), 320);
            else select(id);
        };
    }
    for (const event of ['pointerdown','dblclick','wheel','keydown'])
        document.addEventListener(event, cancelLink, {capture:true, passive:true});
    const attitude = new AxisView($('triad'));
    const scope = new ScopeView($('plot'), linked(['scope'], id => {
        if (!terminal.reveal(id)) toast('对应报文已超出终端预览范围');
        else if ($('panels').dataset.screen === 'scope') screen('desk');
    }));
    const terminal = new TerminalView(post, toast, linked(['terminal'], id => {
        if (studio.page === 3 && studio.split) {
            post('frame', {id, action: 'plot'});
            return;
        }
        if (!scope.reveal(id)) toast('这条报文没有可定位的采样值');
        else if ($('panels').dataset.screen === 'terminal') screen('desk');
    }));
    const mqtt = new MqttView(post, toast);

    function updateAngles() {
        const angles = attitude.angles;
        for (const key of ['roll', 'pitch', 'yaw']) {
            const degrees = Math.abs(angles[key]) < .005 ? 0 : angles[key];
            text(key, attitude.valid ? degrees.toFixed(2) + '°' : '—');
        }
        text('axisMode', !attitude.valid ? '等待数据' :
            performance.now() - lastOrientation > 2000 ? '保留末帧' : attitude.mode);
        $('axisZero').disabled = !attitude.valid;
        $('axisZero').classList.toggle('on', attitude.relative);
        text('axisZero', attitude.relative ? '取消归零' : '归零');
    }

    function screen(view, notify = true) {
        cancelLink();
        if (notify && $('panels').dataset.screen === 'studio') {
            studio.leaving = true;
            post('page', {group: -1});
        }
        $('panels').dataset.screen = view;
        $('channelList').hidden = true;
        const screenName = view === 'studio' ? ({1:'terminal',5:'tools'})[studio.page] : view;
        const selected = screenName ? document.querySelector('nav [data-screen="' + screenName + '"]') :
            document.querySelector('nav [data-page="' + studio.page + '"]');
        workbenchMotion.select(view, selected);
        if (view === 'mqtt') mqtt.render();
        for (const b of all('[data-grow]')) {
            const full = view === b.dataset.grow;
            setIcon(b.firstElementChild, full ? 'collapse' : 'expand');
            b.title = full ? '返回工作台' : '展开视图';
        }
        if (view === 'tools' && $('bytes').value.trim()) calculate();
        requestAnimationFrame(() => { scope.draw(); attitude.draw(); });
    }

    const studio = new Studio(post, screen);
    function page(group, tab = 0) {
        if (dialog.open) dialog.close();
        post('page', {group, tab});
    }

    all('button[data-screen]').forEach(b => { b.onclick = () => screen(b.dataset.screen); });
    all('button[data-page]:not(#catalog button)').forEach(b => { b.onclick = () => page(+b.dataset.page, Number(b.dataset.tab || 0)); });
    const designs = new Designs(post, scope, attitude);
    const updates = new UpdatePanel(post, size);
    $('newSession').onclick = () => post('newSession');
    all('[data-grow]').forEach(b => {
        b.onclick = () => screen($('panels').dataset.screen === 'desk' ? b.dataset.grow : 'desk');
    });
    $('axisHome').onclick = () => attitude.home();
    $('axisZero').onclick = () => { attitude.zero(); updateAngles(); };
    $('bytes').oninput = () => {
        text('byteSize', '');
        for (const id of ['crc16','crc32','lrc']) text(id, '—');
    };
    function calculate() {
        $('bytes').oninput();
        post('crc', {hex: $('bytes').value});
    }
    $('calc').onclick = calculate;
    $('bytes').onkeydown = event => {
        if (event.key === 'Enter' && !event.shiftKey) {
            event.preventDefault();
            calculate();
        }
    };
    for (const [key, label] of Object.entries(modes)) $('mode').add(new Option(label, key));
    $('mode').onchange = () => post('mode', {mode: $('mode').value});
    $('record').onclick = () => post('record');
    $('clearAll').querySelector('.close').onclick = () => $('clearAll').close();
    $('confirmClear').onclick = () => { $('clearAll').close(); post('clear'); };

    const quickBaud = new BaudControl($('quickBaud'), 'baud');
    function updateSerialButton() {
        $('openSerial').disabled = !$('port').value || !$('baud').validity.valid;
    }

    function ports(names) {
        const port = $('port');
        const selected = dialog.open ? port.value : state.port;
        port.replaceChildren(new Option(names.length ? '请选择串口' : '未发现串口', ''));
        for (const name of names) port.add(new Option(name, name));
        if (names.includes(selected)) port.value = selected;
        updateSerialButton();
    }

    function openConnection() {
        if (state.replay) return page(4);
        // 连接中的整组参数由 fieldset 禁用，断开后无需重新打开弹窗。
        quickBaud.render(state.baud, false, (value, valid, commit) => {
            updateSerialButton();
            // 编辑途中不发送残缺的速率。选定预设或结束输入后再同步到本机配置。
            if (valid && commit) post('baud', {baud: Number(value)});
        });
        for (const key of ['bits','stop','parity','flow']) {
            if (state[key]) $(key).value = state[key];
        }
        $('port').value = state.port || '';
        $('openSerial').disabled = true;
        post('ports');
        dialog.showModal();
    }
    $('device').onclick = () =>
        !state.replay && state.source && state.source !== 'serial' ? page(7) : openConnection();
    $('chooseDevice').onclick = () => $('connect').click();
    $('port').onchange = updateSerialButton;
    $('connect').onclick = () => {
        if (state.replay) return page(4);
        if (state.active) return post('disconnect');
        if ($('panels').dataset.screen === 'mqtt' || state.source === 'mqtt') {
            screen('mqtt');
            return $('mqConnect').click();
        }
        if (state.source && state.source !== 'serial') return page(7);
        openConnection();
    };
    $('stopLink').onclick = () => post('disconnect');
    $('refresh').onclick = () => post('ports');
    dialog.querySelector('.close').onclick = () => dialog.close();
    $('openSerial').onclick = () => {
        if (!quickBaud.validate() || !$('port').value) return;
        post('connect', {
            port: $('port').value, baud: Number($('baud').value), bits: Number($('bits').value),
            stop: Number($('stop').value), parity: $('parity').value, flow: $('flow').value
        });
    };

    function paintState(s) {
        if (s.baudRates) BaudControl.configure(s);
        const changed = s.active !== state.active || s.replay !== state.replay;
        if (s.active && !state.active && dialog.open) dialog.close();
        if (s.design !== state.design) designs.apply(s.design);
        // 新解析协议可能使用完全不同的通道，旧通道不能一直占满 16 个位置。
        if (state.mode && state.mode !== s.mode) {
            cancelLink();
            scope.reset();
            attitude.reset();
            updateAngles();
        }
        studio.state(s);
        state = s;
        mqtt.update(s);
        text('project', s.project || '本机配置');
        text('caption', s.replay ? '离线回放' : !s.active ? '未连接' :
            s.caption + (s.source === 'serial' ? ' · ' + s.baud : ''));
        $('device').querySelector('.led').classList.toggle('live', s.ready);
        if (changed) {
            $('connect').querySelector('span').textContent = s.replay ? '回放控制' : s.active ? '断开连接' : '连接设备';
            $('connect').classList.toggle('live', s.active);
            setIcon($('connect').firstElementChild, s.replay ? 'history' : s.active ? 'stop' : 'plug');
            $('currentLink').hidden = !s.active;
            dialog.querySelector('fieldset').disabled = s.active || s.replay;
            $('chooseDevice').hidden = s.active || s.replay;
            $('plotHint').querySelector('p').textContent = s.active || s.replay ?
                '等待可解析的数值通道' : '连接设备或打开录制以查看波形';
        }
        $('currentLink').querySelector('p').textContent = s.caption;
        $('record').disabled = (!s.ready && !s.recording) || s.replay;
        $('record').classList.toggle('on', s.recording);
        $('record').title = (s.recording ? '停止录制' : '录制') + ' · Ctrl + R';
        $('record').querySelector('span').textContent = s.recording ? '停止录制' : '录制';
        $('mode').value = s.mode;
        $('mode').disabled = s.replay;
        text('status', s.replay ? '只读回放' : s.ready ? '已连接' : s.active ? '等待连接' : '设备离线');
        $('status').classList.toggle('live', s.ready);
        text('rx', 'RX  ' + size(s.rx));
        text('tx', 'TX  ' + size(s.tx));
        text('throughput', size(s.rate) + '/s');
        terminal.setState(s);
    }

    document.addEventListener('keydown', e => {
        if (e.defaultPrevented || e.repeat || e.isComposing || document.querySelector('dialog[open]')) return;
        if (e.key === 'Escape') {
            if (!$('channelList').hidden) $('channelList').hidden = true;
            else if ($('panels').dataset.screen === 'studio') $('back').click();
            else screen('desk');
        } else if (e.ctrlKey && e.shiftKey && e.code === 'KeyL' && !state.replay) {
            $('clearAll').showModal();
        } else if (e.ctrlKey && e.code === 'KeyO') post('open');
        else if (e.ctrlKey && e.code === 'KeyN') post('newSession');
        else if (e.ctrlKey && e.code === 'KeyJ') {
            if (studio.page === 1) screen('terminal');
            else page(1);
        } else if (e.ctrlKey && e.key === 'Enter' && studio.page === 1 && !studio.leaving &&
                   $('panels').dataset.screen === 'studio' && state.ready && !state.replay &&
                   e.target.matches('#formContent textarea:not([readonly]):not(:disabled)')) post('transmit');
        else if (e.ctrlKey && e.code === 'KeyB') page(7);
        else if (e.key === 'F1') $('help').click();
        else if (e.key === 'F5') $('connect').click();
        else if (e.ctrlKey && e.code === 'KeyR') $('record').click();
        else if (e.ctrlKey && e.code === 'KeyF') {
            const view = $('panels').dataset.screen;
            if (!['desk','terminal','tools','mqtt'].includes(view)) screen('terminal');
            const field = $(view === 'tools' ? 'toolSearch' : view === 'mqtt' ? 'mqSearch' : 'search');
            field.focus();
            field.select();
        } else if (e.altKey && ['1','2','3','4'].includes(e.key)) {
            if (e.key === '4') page(5,2);
            else screen(['desk','terminal','scope','axis'][Number(e.key)]);
        } else return;
        e.preventDefault();
    });

    // 处理来自 C++ 的增量批次。reset 总在新会话首批数据之前到达。
    api.addEventListener('message', event => {
        const msg = event.data;
        switch (msg.type) {
        case 'panel': studio.render(msg); break;
        case 'home': screen(['mqtt','tools'].includes(msg.view) ? msg.view : 'desk', false); break;
        case 'logReset': terminal.reset(); break;
        case 'focus': terminal.reveal(msg.id); break;
        case 'state': paintState(msg); break;
        case 'update': updates.render(msg); break;
        case 'ports': ports(msg.ports); break;
        case 'mqttData': mqtt.append(msg); break;
        case 'reset':
            cancelLink();
            mqtt.clear();
            dropped = 0;
            text('skip', '');
            terminal.reset();
            scope.reset();
            attitude.reset();
            updateAngles();
            break;
        case 'data':
            scope.update(msg.samples);
            if (attitude.update(msg.samples)) {
                lastOrientation = performance.now();
                updateAngles();
            }
            terminal.update(msg.events);
            if (msg.droppedSamples || msg.droppedEvents) {
                dropped += msg.droppedSamples + msg.droppedEvents;
                text('skip', '预览跳过 ' + dropped + ' 条');
            }
            break;
        case 'notice': toast(msg.text, msg.error); break;
        case 'crc':
            text('byteSize', msg.size + ' B');
            for (const key of ['crc16', 'crc32', 'lrc']) text(key, msg[key]);
            break;
        }
    });
    setInterval(updateAngles, 1000);
    screen('desk', false);
    post('ready');
})();
