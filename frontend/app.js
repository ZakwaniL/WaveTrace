// 界面只接收白名单消息。界面不打开端口，也不把设备文本作为 HTML 执行。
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
    function linked(select, target = 'scope') {
        return id => {
            cancelLink();
            // 波形可见时直接联动。只有定位需要改变布局时才等待双击。
            if (panes.view === 'terminal' && !panes.has(target))
                linkedTimer = setTimeout(() => select(id), 320);
            else select(id);
        };
    }
    for (const event of ['pointerdown','dblclick','wheel','keydown'])
        document.addEventListener(event, cancelLink, {capture:true, passive:true});
    const attitude = new AxisView($('triad'));
    const scope = new ScopeView($('plot'), linked(id => {
        if (!terminal.reveal(id)) toast('对应报文已超出终端预览范围');
        else panes.revealLog();
    },'terminal'));
    const terminal = new TerminalView(post, toast, linked(id => {
        if (studio.page === 3 && studio.split) {
            post('frame', {id, action: 'plot'});
            return;
        }
        if (!scope.reveal(id)) toast('这条报文没有可定位的采样值');
        else if (!panes.has('scope')) panes.toggle('scope');
    }));
    const mqtt = new MqttView(post, toast);
    const channels = new ChannelViews(post, toast);
    const spectrum = new SpectrumView(post, toast);
    const serialRate = new SerialRateView(() => state);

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

    const panes = new Panes(post, () => {
        cancelLink();
        $('channelList').hidden = true;
        requestAnimationFrame(() => { scope.draw(); attitude.draw(); });
    });

    let spectrumSuspended = false;
    function screen(view, notify = true) {
        cancelLink();
        const suspend = view !== 'terminal' && panes.has('spectrum');
        if (suspend !== spectrumSuspended) {
            spectrumSuspended = suspend;
            post('options', {spectrumVisible:!suspend});
        }
        if (notify && $('panels').dataset.screen === 'studio') {
            studio.leaving = true;
            post('page', {group: -1});
        }
        $('panels').dataset.screen = view;
        $('channelList').hidden = true;
        panes.refresh();
        workbenchMotion.select(view, studio.selection(view));
        if (view === 'mqtt') mqtt.render();
        if (view === 'serialRate') serialRate.open();
        channels.show(view);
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
        if (state.replay || state.active) return;
        if ($('panels').dataset.screen !== 'terminal') screen('terminal');
        // 只由终端页发起串口连接，不复用上次活动的数据源。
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
    $('port').onchange = updateSerialButton;
    $('connect').onclick = () => {
        if (state.active) {
            if (state.source === 'serial') post('disconnect');
            return;
        }
        openConnection();
    };
    function toggleCurrent() {
        if (state.replay) return;
        if (channels.current) return channels.current.connect.click();
        const view = $('panels').dataset.screen;
        if (view === 'mqtt') return $('mqConnect').click();
        if (view === 'studio' && studio.page === 7) return $('openDevice').click();
        if (view === 'terminal') $('connect').click();
    }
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
        if (s.design !== state.design) designs.apply(s.design);
        // 新解析协议可能使用完全不同的通道，旧通道不能一直占满 16 个位置。
        if (state.mode && state.mode !== s.mode) {
            cancelLink();
            scope.reset();
            spectrum.reset();
            attitude.reset();
            updateAngles();
        }
        if (s.orientation && JSON.stringify(s.orientation) !== JSON.stringify(state.orientation)) {
            attitude.configure(s.orientation);
            scope.configure(s.orientation);
            updateAngles();
        }
        panes.sync(s,state);
        if (s.spectrum) spectrum.update(s.spectrum);
        const wasLinked = studio.split;
        studio.state(s);
        if (studio.split !== wasLinked) panes.refresh();
        state = s;
        mqtt.update(s);
        channels.update(s);
        text('project', s.project || '本机配置');
        const serial = s.active && s.source === 'serial';
        const useOther = s.active && !serial;
        const source = s.replay ? '只读回放' : !s.active ? '' :
            s.caption + (serial ? ' · ' + s.baud + ' bps' : '');
        text('caption', source);
        text('terminalSource', source);
        $('terminalSource').hidden = !s.replay && !useOther;
        $('connect').hidden = $('connect').disabled = s.replay || useOther;
        const connect = $('connect');
        if (connect.classList.contains('live') !== serial) {
            connect.classList.toggle('live', serial);
            connect.querySelector('span').textContent = serial ? '断开串口' : '串口设置';
            connect.title = serial ? '断开当前串口 · F5' : '选择串口与通信参数 · Ctrl+B';
            setIcon(connect.firstElementChild, serial ? 'stop' : 'plug');
        }
        dialog.querySelector('fieldset').disabled = s.active || s.replay;
        if ((s.active || s.replay) && dialog.open) dialog.close();
        const hint = $('plotHint').querySelector('p');
        const waiting = s.active || s.replay ? '等待可解析的数值通道' : '连接后显示波形';
        if (hint.textContent !== waiting) hint.textContent = waiting;
        $('record').disabled = (!s.ready && !s.recording) || s.replay;
        $('record').classList.toggle('on', s.recording);
        $('record').title = (s.recording ? '停止录制' : '录制') + ' · Ctrl + R';
        $('record').querySelector('span').textContent = s.recording ? '停止录制' : '录制';
        $('mode').value = s.mode;
        $('mode').disabled = $('editProtocol').disabled = s.replay;
        text('status', s.replay ? '只读回放' : s.ready ? '已连接' : s.active ? '等待连接' : '设备离线');
        $('status').classList.toggle('live', s.ready);
        text('rx', 'RX  ' + size(s.rx));
        text('tx', 'TX  ' + size(s.tx));
        text('throughput', size(Math.round(s.rate)) + '/s');
        terminal.setState(s);
    }

    document.addEventListener('keydown', e => {
        if (e.defaultPrevented || e.repeat || e.isComposing || document.querySelector('dialog[open]')) return;
        if (e.key === 'Escape') {
            if (!$('channelList').hidden) $('channelList').hidden = true;
            else if (!panes.escape()) {
                if (panes.view === 'studio') $('back').click();
                else if (panes.view === 'serialRate') screen('tools');
                else screen('terminal');
            }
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
        else if (e.ctrlKey && e.code === 'KeyB') {
            if (state.active) toast('请先断开当前连接，再配置串口');
            else openConnection();
        }
        else if (e.key === 'F1') $('help').click();
        else if (e.key === 'F5') toggleCurrent();
        else if (e.ctrlKey && e.code === 'KeyR') $('record').click();
        else if (e.ctrlKey && e.code === 'KeyF') {
            const view = $('panels').dataset.screen;
            if (!channels.current && !['terminal','tools','mqtt'].includes(view)) screen('terminal');
            panes.revealSearch();
            const field = channels.current?.search || $(view === 'tools' ? 'toolSearch' : view === 'mqtt' ? 'mqSearch' : 'search');
            field.focus();
            field.select();
        } else if (e.altKey && ['1','2','3','4'].includes(e.key)) {
            if (e.key === '4') page(5,2);
            else {
                screen('terminal');
                panes.set(['split','scope','axis'][Number(e.key)-1]);
            }
        } else return;
        e.preventDefault();
    });

    // 处理来自 C++ 的增量批次。reset 总在新会话首批数据之前到达。
    api.addEventListener('message', event => {
        const msg = event.data;
        switch (msg.type) {
        case 'panel': studio.render(msg); break;
        case 'home': screen(['mqtt','tools','tcp','udp','ble','serialRate'].includes(msg.view) ? msg.view : 'terminal', false); break;
        case 'logReset': terminal.reset(); break;
        case 'focus': panes.revealLog(); terminal.reveal(msg.id); break;
        case 'state': paintState(msg); break;
        case 'update': updates.render(msg); break;
        case 'ports': ports(msg.ports); break;
        case 'mqttData': mqtt.append(msg); break;
        case 'channelData': channels.append(msg); break;
        case 'reset':
            cancelLink();
            mqtt.clear();
            channels.reset();
            dropped = 0;
            text('skip', '');
            terminal.reset();
            scope.reset();
            spectrum.reset();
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
        case 'notice':
            if (msg.error) channels.stop();
            toast(msg.text, msg.error);
            break;
        case 'crc':
            text('byteSize', msg.size + ' B');
            for (const key of ['crc16', 'crc32', 'lrc']) text(key, msg[key]);
            break;
        }
    });
    setInterval(updateAngles, 1000);
    screen('terminal', false);
    post('ready');
})();
