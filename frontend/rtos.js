// FreeRTOS 采集控制与时间轴。所有显示时间来自设备时钟，单位为 µs。
(() => {
    'use strict';
    const number = value => value == null ? '—' : value.toLocaleString('en-US');
    const cpu = value => value == null ? '—' : value.toFixed(1) + '%';
    const bytes = n => {
        if (n == null) return '—';
        if (n < 1024) return n + ' B';
        if (n < 1048576) return +(n / 1024).toFixed(1) + ' KiB';
        return +(n / 1048576).toFixed(2) + ' MiB';
    };
    const time = us => us == null ? '—' : us < 1000 ? +us.toFixed(2) + ' µs'
        : us < 1000000 ? +(us / 1000).toFixed(3) + ' ms' : +(us / 1000000).toFixed(6) + ' s';
    const limit = (value, min, max) => Math.min(max, Math.max(min, value));
    const taskStates = ['运行', '就绪', '阻塞', '挂起', '删除', '未知'];
    const objectTypes = ['', '队列', '二值信号量', '计数信号量', '互斥锁', '递归互斥锁', '定时器'];
    const label = item => item.name || '#' + item.id;
    const sortFields = {
        tasks:['name','state','priority','cpu','stackMinFree','switches'],
        objects:['name','type','value','owner','sends']
    };
    const laneId = item => item.historical ? 'h' + item.id + ':' + item.generation :
        (item.isr ? 'i' : 't') + item.id;
    const text = (el, value) => {
        if (el.textContent !== value) el.textContent = value;
    };
    const icon = name => `<i data-icon="${name}"></i>`;
    const button = (id, glyph, title, caption = '', style = 'icon') =>
        `<button id="rt-${id}" class="${style}" title="${title}" aria-label="${title}">${icon(glyph)}${caption}</button>`;
    const expand = name => button('expand-' + name, 'expand', '放大面板');
    const tab = (group, id, name) => `<button data-${group}="${id}">${name}</button>`;

    function template() {
        return `<div class="panel rt-head">
            <div class="bar">
                <h2>${icon('chip')}FreeRTOS</h2>
                <span id="rt-status"></span><span id="rt-link" class="spacer"></span>
                ${button('guide', 'folder', '打开 FreeRTOS 采集库和接入说明', '<span>采集库</span>', 'quiet')}
                <select id="rt-source" aria-label="数据来源" title="数据来源">
                    <option value="terminal">终端接收</option>
                    <option value="probe">RTT 直连</option>
                    <option value="rtt">RTT / SWO</option>
                    <option value="file" id="rt-file" hidden>离线回放</option>
                    <option value="open">打开录制…</option>
                </select>
                <input id="rt-port" aria-label="本机 RTT TCP 端口" title="本机 RTT TCP 端口" type="number" min="1" max="65535" value="19021" hidden>
                ${button('configure', 'tune', '配置数据来源')}
                <div id="rt-live">
                    ${button('record', 'record', '开始录制原始数据')}
                    ${button('pause', 'pause', '冻结显示，继续采集和录制')}
                    ${button('start', 'plug', '开始采集', '<span>开始采集</span>', 'primary')}
                </div>
                <div id="rt-replay" hidden>
                    <input type="range" min="0" max="10000" step="1" id="rt-seek" aria-label="回放进度">
                    <select id="rt-speed" aria-label="回放速度">
                        ${[0.25,0.5,1,2,4].map(n => `<option value="${n}">${n}×</option>`).join('')}
                    </select>
                    ${button('play', 'send', '播放录制', '<span>播放</span>', 'primary')}
                </div>
                ${button('clear', 'trash', '清空视图')}
            </div>
            <div class="rt-metrics">
                <div title="多核按各核心空闲时间归一化，任务列表按单核显示"><span>CPU 占用</span><strong id="rt-cpu"></strong></div>
                <div><span>任务数</span><strong id="rt-count"></strong></div>
                <div><span>切换 / 秒</span><strong id="rt-rate"></strong></div>
                <div><span>堆剩余</span><strong id="rt-heap"></strong></div>
                <div><span>解析帧</span><strong id="rt-frames"></strong></div>
                <div><span>缺帧 / 坏帧 / 丢事件</span><strong id="rt-loss"></strong></div>
            </div>
        </div>
        <div class="panel rt-schedule">
            <div class="bar">
                <h2>${icon('layers')}调度时间轴</h2>
                <span class="tag" id="rt-window" title="当前可见时间跨度"></span>
                <span class="spacer" id="rt-warning" role="status"></span>
                <span id="rt-delta"></span>
                ${button('measure', 'ruler', '拖动 A、B 游标测量时间差')}
                ${button('out', 'minus', '缩小时间轴')}
                ${button('in', 'plus', '放大时间轴')}
                ${button('fit', 'reset', '适应全部调度片段')}
                ${button('follow', 'follow', '跟随最新调度')}
                ${expand('schedule')}
            </div>
            <div class="rt-chart">
                <canvas id="rt-axis" aria-hidden="true"></canvas>
                <div id="rt-scroll"><div id="rt-lanes">
                    <canvas tabindex="0" id="rt-trace" aria-label="调度片段，滚轮缩放，拖动平移，左右方向键平移，加减键缩放"></canvas>
                </div></div>
                <div id="rt-empty" class="rt-empty"></div>
            </div>
            <div class="rt-caption">
                <span id="rt-hint" class="spacer"></span>
                <span id="rt-duration"></span>
            </div>
        </div>
        <div class="panel rt-detail">
            <div class="bar">
                <div class="switch">
                    ${tab('tab','tasks','任务')}${tab('tab','objects','内核对象')}
                    ${tab('tab','faults','异常')}${tab('tab','threads','OpenOCD')}
                </div>
                <span class="spacer"></span>
                <input type="search" id="rt-filter" aria-label="筛选任务和内核对象" placeholder="筛选">
                ${expand('detail')}
            </div>
            <div id="rt-list">
                <table><thead></thead><tbody></tbody></table>
                <div id="rt-list-empty" class="rt-empty"></div>
            </div>
            <div id="rt-inspect" hidden></div>
            <div id="rt-threads" hidden>
                <div><label for="rt-gdb">本机 GDB 端口</label>
                    <input id="rt-gdb" type="number" min="1" max="65535" value="3333">
                    ${button('query', 'refresh', '通过 OpenOCD 只读查询线程列表', '读取线程', '')}
                </div>
                <span>连接 GDB 可能暂停目标。请先启用 OpenOCD 的 FreeRTOS 线程支持。</span>
                <pre id="rt-thread-text"></pre>
            </div>
        </div>
        <div class="panel rt-trend">
            <div class="bar">
                <h2>${icon('rateChart')}趋势</h2>
                <span class="spacer"></span>
                <div class="switch">${tab('metric','cpu','CPU')}${tab('metric','heapFree','堆剩余')}</div>
                ${expand('trend')}
            </div>
            <div class="rt-plot">
                <canvas id="rt-plot" aria-label="CPU 或堆剩余趋势"></canvas>
                <div class="rt-empty" id="rt-plot-empty"></div>
            </div>
            <div class="rt-caption"><span id="rt-trend-stats" class="spacer"></span></div>
        </div>`;
    }

    window.RtosPage = class RtosPage {
        constructor(post, toast) {
            this.send = (action, data = {}) => post('rtos', { action, ...data });
            this.toast = toast;
            this.root = document.getElementById('rtos');
            this.root.innerHTML = template();
            this.$ = id => document.getElementById('rt-' + id);
            this.root.querySelectorAll('[data-icon]').forEach(el => window.setIcon(el, el.dataset.icon));
            this.data = { source:'terminal', tasks:[], objects:[], faults:[], history:[], timeline:[] };
            this.tab = 'tasks';
            this.sort = {};
            this.metric = 'cpu';
            this.resetView();
            this.bindControls();
            this.bindChart();
            this.observer = new ResizeObserver(() => this.schedule());
            ['scroll', 'plot'].forEach(id => this.observer.observe(this.$(id)));
            new MutationObserver(() => this.schedule()).observe(document.documentElement, {attributes:true,attributeFilter:['class','style']});
        }
        enter() { this.visible = true; this.schedule(); this.send('status'); }
        leave() { this.visible = false; this.send('hide'); }
        settings() {
            return { source:this.$('source').value, port:+this.$('port').value, gdbPort:+this.$('gdb').value,
                tab:this.tab, metric:this.metric, following:this.follow, taskId:this.selected ?? null };
        }
        resetView() {
            this.selected = this.object = this.fault = null;
            this.span = this.left = this.cursors = this.drag = this.hover = this.view = null;
            this.follow = true;
            this.autoSpan = true;
            this.colorMap = new Map();
            this.$('scroll').scrollTop = 0;
            this.$('list').scrollTop = 0;
        }
        receive(msg) {
            if (msg.error) this.toast(msg.error, true);
            if (!msg.tasks) {
                if (msg.threadText != null) {
                    this.data.threadText = msg.threadText;
                    this.schedule();
                }
                return;
            }
            const prev = this.data;
            const newFile = msg.source === 'file' &&
                (msg.fileRevision !== prev.fileRevision || msg.fileName !== prev.fileName);
            const newStream = msg.source !== prev.source || newFile ||
                (!prev.running && msg.running);
            if (newStream || msg.frames < prev.frames || msg.nowUs < prev.nowUs) {
                const keepZoom = !newStream && msg.source === 'file' && !this.autoSpan;
                const span = this.span;
                this.resetView();
                if (keepZoom) { this.autoSpan = false; this.span = span; }
            }
            this.data = msg;
            if (msg.running || newStream || msg.fileName !== prev.fileName)
                this.$('source').value = msg.source;
            if (msg.source === 'probe' && msg.running && msg.port) this.$('port').value = msg.port;
            this.schedule();
        }
        schedule(chartOnly = false) {
            if (!chartOnly) this.refreshData = true;
            if (!this.visible || this.frame) return;
            this.frame = requestAnimationFrame(() => {
                this.frame = 0;
                if (!this.visible || this.root.hidden) return;
                this.paint();
            });
        }
        setIcon(id, glyph, title) {
            const button = this.$(id);
            const target = button.querySelector('i');
            if (target.dataset.icon !== glyph) window.setIcon(target, glyph);
            if (button.title !== title) {
                button.title = title;
                button.setAttribute('aria-label',title);
            }
        }
        bindControls() {
            const $ = this.$;
            const click = (id, handler) => $(id).addEventListener('click', handler);
            const portNumber = id => {
                const port = +$(id).value;
                if (Number.isInteger(port) && port >= 1 && port <= 65535) return port;
                this.toast('端口范围为 1 至 65535',true);
                $(id).focus();
                return 0;
            };
            click('guide', () => this.send('guide'));
            click('configure', () => this.navigate?.($('source').value === 'rtt' ? '5-7' : 'terminal'));
            $('source').onchange = () => {
                if ($('source').value === 'open') {
                    $('source').value = this.previousSource;
                    this.send('open');
                } else {
                    if (this.data.playing && $('source').value !== 'file') this.send('pause');
                    this.schedule();
                }
            };
            click('start', () => {
                if (this.data.running) return this.send('stop');
                const source = $('source').value;
                if (source !== 'probe') return this.send('start', {source});
                const port = portNumber('port');
                if (port) this.send('start', {source,port});
            });
            click('record', () => this.send(this.data.recording ? 'finish' : 'record'));
            click('pause', () => this.send(this.data.paused ? 'resume' : 'pause'));
            click('clear', () => this.send('clear'));
            click('play', () => this.send(this.data.playing ? 'pause' : 'play'));
            $('speed').onchange = () => this.send('speed', {speed:+$('speed').value});
            $('seek').oninput = () => {
                this.seeking = true;
                $('seek').title = time(this.data.durationUs * $('seek').value / 10000);
            };
            $('seek').onchange = () => {
                this.seeking = false;
                this.send('seek',{position:+$('seek').value / 10000});
            };
            $('seek').onpointercancel = () => { this.seeking = false; };
            click('query', () => {
                const port = portNumber('gdb');
                if (port) this.send('threads',{port});
            });
            for (const name of ['schedule','detail','trend']) {
                click('expand-' + name, () => {
                    const full = this.root.dataset.full === name ? '' : name;
                    this.root.dataset.full = full;
                    this.setIcon('expand-' + name, full ? 'collapse' : 'expand', full ? '还原面板' : '放大面板');
                    this.schedule();
                });
            }
            for (const el of this.root.querySelectorAll('button[data-tab]'))
                el.onclick = () => this.selectTab(el.dataset.tab);
            for (const el of this.root.querySelectorAll('[data-metric]'))
                el.onclick = () => { this.metric = el.dataset.metric; this.plotX = null; this.schedule(); };
            $('filter').oninput = () => { $('list').scrollTop = 0; this.schedule(); };
            $('list').onclick = e => {
                const sort = e.target.closest('[data-rt-sort]');
                if (sort) {
                    const field = sort.dataset.rtSort, order = this.sort[this.tab];
                    const first = field === 'name' ? 1 : -1;
                    this.sort[this.tab] = order?.field !== field ? { field, direction:first } :
                        order.direction === first ? { field, direction:-first } : null;
                    $('list').scrollTop = 0;
                    this.schedule();
                    return;
                }
                const key = e.target.closest('tr')?.dataset.key;
                if (key == null) return;
                const field = {tasks:'selected',objects:'object',faults:'fault'}[this.tab];
                this[field] = this[field] === key ? null : key;
                if (this.tab === 'tasks' && this.selected) this.scrollLane('t' + key);
                this.schedule();
            };
        }
        controls() {
            const $ = this.$, d = this.data, source = $('source').value;
            this.previousSource = source;
            const file = d.source === 'file';
            const replay = file && source === 'file';
            $('file').hidden = !file;
            $('live').hidden = replay;
            $('replay').hidden = !replay;
            $('source').disabled = !!d.running;
            $('port').hidden = source !== 'probe';
            $('port').disabled = !!d.running;
            $('configure').hidden = source === 'probe' || source === 'file';
            $('record').disabled = $('pause').disabled = !d.running;
            $('record').classList.toggle('on', !!d.recording);
            $('pause').classList.toggle('on', !!d.paused && !file);
            $('start').classList.toggle('rt-stop', !!d.running);
            this.setIcon('record', d.recording ? 'stop' : 'record', d.recording ? '结束录制 · ' + bytes(d.recordedBytes) : '开始录制原始数据');
            this.setIcon('pause', d.paused ? 'follow' : 'pause', d.paused ? '恢复实时显示' : '冻结显示，继续采集和录制');
            const action = d.running ? '停止采集' : '开始采集';
            this.setIcon('start', d.running ? 'stop' : 'plug',action);
            text($('start').querySelector('span'),action);
            this.setIcon('clear','trash',file ? '关闭录制文件' : '清空视图');
            $('clear').disabled = !file && !d.bytes && !d.frames && !d.errors;
            if (replay) {
                $('play').disabled = $('seek').disabled = !d.durationUs;
                $('speed').value = d.speed;
                if (!this.seeking) {
                    $('seek').value = d.position * 10000;
                    $('seek').title = time(d.elapsedUs) + ' / ' + time(d.durationUs);
                }
                const play = d.playing ? '暂停' : '播放';
                this.setIcon('play', d.playing ? 'pause' : 'send',play);
                text($('play').querySelector('span'), play);
            }
            const status = file ? (d.playing ? '回放中' : '离线') : !d.running ? (d.bytes ? '已停止' : '未采集')
                : d.paused ? '已冻结' : !d.connected ? '等待连接' : d.recording ? '录制中' : '采集中';
            text($('status'),status);
            $('status').dataset.state = d.playing || (d.running && d.connected && !d.paused) ? 'active' : d.running ? 'wait' : '';
            const link = file ? d.fileName : source === d.source ? d.linkName :
                source === 'probe' ? '本机 TCP 端口' : source === 'rtt' ? '监听 RTT / SWO 日志' : '监听终端连接';
            text($('link'), link || '');
            $('link').title = link || '';
            text($('warning'), d.warning || '');
            $('warning').title = d.warning || '';
            text($('cpu'),cpu(d.cpu));
            text($('rate'),number(d.switchRate));
            $('rate').title = '累计切换 ' + number(d.switches);
            text($('count'), String(d.tasks.length));
            text($('frames'), number(d.frames || 0));
            $('frames').title = '接收 ' + bytes(d.bytes || 0);
            text($('heap'), bytes(d.heapFree));
            $('heap').title = '总堆 ' + bytes(d.heapTotal) + ' · 最低剩余 ' + bytes(d.heapMinFree);
            text($('loss'), [d.lost,d.errors,d.dropped].map(n => number(n || 0)).join(' / '));
            $('loss').classList.toggle('rt-bad', !!(d.lost || d.errors || d.dropped));
            $('loss').title = $('loss').textContent;
            text($('duration'), file ? time(d.elapsedUs) + ' / ' + time(d.durationUs) :
                (d.recording ? (d.paused ? '录制中' : '录制 ' + bytes(d.recordedBytes)) + '  ·  ' : '') + '设备时间 ' + time(d.nowUs));
        }
        selectTab(name) {
            this.tab = name;
            this.$('filter').value = '';
            this.$('list').scrollTop = 0;
            this.$('list').scrollLeft = 0;
            this.schedule();
        }
        // 重用行节点，刷新统计值时保留滚动位置和用户选择。
        details() {
            const $ = this.$, d = this.data, tab = this.tab;
            const threads = tab === 'threads';
            for (const btn of this.root.querySelectorAll('button[data-tab]')) {
                btn.classList.toggle('on',btn.dataset.tab === tab);
                if (btn.dataset.tab === 'faults') {
                    text(btn, d.faults.length ? '异常 ' + d.faults.length : '异常');
                    btn.classList.toggle('rt-bad',!!d.faults.length);
                }
            }
            $('threads').hidden = !threads;
            $('list').hidden = threads;
            $('filter').hidden = threads || tab === 'faults';
            if (threads) {
                $('inspect').hidden = true;
                text($('thread-text'), d.threadText || '请确认调试端口未被占用，再点击读取线程。');
                return;
            }
            const table = $('list').querySelector('table');
            const header = {
                tasks: ['任务','状态','优先级','CPU','栈最小剩余','切换'],
                objects: ['对象','类型','当前 / 容量','持有者','发送 / 接收'],
                faults: ['设备时间','异常','任务','PC','LR']
            }[tab];
            const task = id => this.taskMap.has(id) ? label(this.taskMap.get(id)) : '#' + id;
            const hex = n => n == null ? '—' : '0x' + n.toString(16).toUpperCase().padStart(8,'0');
            const body = table.tBodies[0];
            if (table.dataset.tab !== tab) {
                table.dataset.tab = tab;
                const fields = sortFields[tab];
                table.tHead.innerHTML = '<tr>' + header.map((name,i) => fields ?
                    '<th><button title="按' + name.split(' / ')[0] + '排序" data-rt-sort="' + fields[i] + '">' + name + '</button></th>' :
                    '<th>' + name + '</th>').join('') + '</tr>';
                body.replaceChildren();
            }
            const filter = $('filter').value.toLowerCase().trim();
            const entries = tab === 'faults' ? d.faults.slice().reverse() :
                d[tab].filter(row => !filter || (label(row) + ' #' + row.id + ' ' +
                    (tab === 'objects' ? objectTypes[row.type] : taskStates[row.state])).toLowerCase().includes(filter));
            $('list-empty').hidden = !!entries.length;
            if (!entries.length) text($('list-empty'),filter ? '没有匹配项' :
                {tasks:'等待任务快照',objects:'等待队列、信号量、互斥锁或定时器快照',faults:'未收到异常报告'}[tab]);
            const order = this.sort[tab];
            for (const cell of table.tHead.rows[0].cells) {
                const field = cell.firstElementChild?.dataset.rtSort;
                if (field) cell.setAttribute('aria-sort', field !== order?.field ? 'none' :
                    order.direction === 1 ? 'ascending' : 'descending');
            }
            if (order) {
                const {field,direction} = order;
                entries.sort((a,b) => {
                    if (field === 'name') return direction * label(a).localeCompare(label(b));
                    if (a[field] == null || b[field] == null) return +(a[field] == null) - +(b[field] == null);
                    return direction * (a[field] - b[field]);
                });
            }
            let detail = '';
            entries.forEach((item,i) => {
                let values, info, selected;
                let key = String(item.id);
                if (tab === 'tasks') {
                    selected = key === this.selected;
                    values = [label(item), taskStates[item.state] || '未知', number(item.priority), cpu(item.cpu),
                        bytes(item.stackMinFree), number(item.switches)];
                    info = `#${key} ${label(item)}  ·  核 ${number(item.core)}  ·  栈最小剩余 / 总量 ${bytes(item.stackMinFree)} / ${bytes(item.stackTotal)}  ·  运行计数 ${number(item.runTime)}\n最近执行 ${time(item.lastUs)}  ·  最短 ${time(item.minUs)}  ·  平均 ${time(item.avgUs)}  ·  最长 ${time(item.maxUs)}`;
                } else if (tab === 'objects') {
                    selected = key === this.object;
                    const timer = item.type === 6;
                    values = [label(item), objectTypes[item.type] || '未知',
                        timer ? '周期 ' + time(item.value) : number(item.value) + ' / ' + number(item.capacity),
                        timer ? (item.active ? '运行中' : '已停止') : item.owner ? task(item.owner) : '—',
                        timer ? '触发 ' + number(item.sends) : number(item.sends) + ' / ' + number(item.receives)];
                    info = `#${key}  ·  ${values.join('  ·  ')}${timer ? item.autoReload ? '  ·  自动重载' : '  ·  单次' : ''}`;
                } else {
                    key = [item.timeUs,item.pc,item.taskId,item.reason].join(':');
                    selected = key === this.fault || (!this.fault && i === 0);
                    // 故障发生后任务句柄可能被复用。缺少当时的名称时只显示 ID。
                    const owner = item.taskId ? item.taskName || '#' + item.taskId : '—';
                    values = [time(item.timeUs),item.reason || '未命名',owner,hex(item.pc),hex(item.lr)];
                    info = values.slice(0,3).join('  ·  ') + '\n' +
                        ['pc','lr','sp','xpsr','cfsr','hfsr','mmfar','bfar'].map(r => r.toUpperCase() + ' ' + hex(item[r])).join('  ');
                }
                if (selected) detail = info;
                const row = body.rows[i] || body.insertRow();
                row.dataset.key = key;
                row.title = info;
                row.classList.toggle('rt-current',selected);
                if (tab === 'tasks') {
                    row.style.setProperty('--lane-color',this.color(laneId(item)));
                    row.style.setProperty('--load',limit(item.cpu || 0,0,100) + '%');
                    row.classList.toggle('rt-running',item.state === 0);
                    row.classList.toggle('rt-stack-empty',item.stackMinFree === 0);
                    const low = item.stackTotal > 0 && item.stackMinFree > 0 && item.stackMinFree * 10 <= item.stackTotal;
                    row.classList.toggle('rt-stack-low',low);
                    if (low) row.title = '栈最小剩余已降至总量的 10% 或以下，请检查栈空间。\n' + info;
                }
                values.forEach((value,j) => text(row.cells[j] || row.insertCell(),value));
            });
            while (body.rows.length > entries.length) body.deleteRow(-1);
            $('inspect').hidden = !detail;
            if (detail) text($('inspect'),detail);
            if (this.reveal && tab === 'tasks') {
                const row = body.querySelector('.rt-current');
                if (row) $('list').scrollTop = Math.max(0,row.offsetTop - table.tHead.offsetHeight);
                this.reveal = false;
            }
        }
        paint() {
            this.taskMap = new Map(this.data.tasks.map(item => [item.id,item]));
            const style = getComputedStyle(document.documentElement);
            this.theme = Object.fromEntries(['chart-line','chart-ink','chart-text','mint','chip','amber','hint',
                'text','success','panel','edge','mono','ui','base'].map(k => [k,style.getPropertyValue('--' + k).trim()]));
            this.light = document.documentElement.classList.contains('light');
            if (this.refreshData) {
                this.refreshData = false;
                this.controls();
                this.details();
            }
            this.timeline();
            this.trend();
        }
        color(key) {
            if (key[0] === 'i') return this.theme.amber;
            if (key[0] === 'h') return this.theme.hint;
            if (this.taskMap.get(+key.slice(1))?.idle) return this.light ? '#99a5b8' : '#818b9c';
            if (!this.colorMap.has(key)) this.colorMap.set(key,this.colorMap.size);
            const colors = this.light ? ['#2073ed','#149e91','#8b63dd','#d97935','#2397c8','#cc5992','#5b9a40','#6366dc'] :
                ['#64aaff','#4bcebd','#b594ff','#f2a16e','#54bde4','#ef88b8','#8fc979','#9195ff'];
            return colors[this.colorMap.get(key) % colors.length];
        }
        canvas(id,width,height) {
            const node = this.$(id);
            const scale = window.devicePixelRatio || 1;
            const w = Math.round(width * scale), h = Math.round(height * scale);
            if (node.width !== w) node.width = w;
            if (node.height !== h) node.height = h;
            const c = node.getContext('2d');
            c.setTransform(scale,0,0,scale,0,0);
            c.clearRect(0,0,width,height);
            c.textAlign = 'left';
            c.textBaseline = 'middle';
            c.font = '11px ' + this.theme.mono;
            return c;
        }
        scrollLane(key) {
            const v = this.view;
            if (!v) return;
            const y = v.keys.indexOf(key) * v.row;
            const scroll = this.$('scroll');
            if (y < scroll.scrollTop || y + v.row > scroll.scrollTop + v.height)
                scroll.scrollTop = y - (v.height - v.row) / 2;
        }
        zoom(factor, fraction = .5) {
            const v = this.view;
            if (!v) return;
            this.autoSpan = false;
            this.span = limit(v.span * factor, 1, v.max - v.min);
            this.left = v.left + (v.span - this.span) * fraction;
            this.follow = this.span === v.max - v.min;
            this.schedule();
        }
        pan(delta) {
            if (!this.view) return;
            this.autoSpan = false;
            this.span = this.view.span;
            this.left = this.view.left + delta;
            this.follow = false;
            this.schedule();
        }
        bindChart() {
            const $ = this.$;
            $('in').onclick = () => this.zoom(.5);
            $('out').onclick = () => this.zoom(2);
            $('fit').onclick = () => {
                this.follow = true;
                this.autoSpan = false;
                this.span = this.cursors = null;
                this.schedule();
            };
            $('follow').onclick = () => {
                if (this.follow) this.pan(0);
                else { this.follow = true; this.schedule(); }
            };
            $('measure').onclick = () => {
                const v = this.view;
                if (!v) return;
                this.cursors = this.cursors ? null : [.3,.7].map(f => v.left + v.span * f);
                if (this.cursors) this.pan(0);
                this.schedule();
            };
            const trace = $('trace'), axis = $('axis');
            $('scroll').onscroll = () => { this.hover = null; this.schedule(true); };
            trace.onkeydown = event => {
                if (!this.view) return;
                if (event.key === 'ArrowRight') this.pan(this.view.span * .1);
                else if (event.key === 'ArrowLeft') this.pan(-this.view.span * .1);
                else if (event.key === '+' || event.key === '=') this.zoom(.5);
                else if (event.key === '-') this.zoom(2);
                else return;
                event.preventDefault();
            };
            for (const node of [trace,axis]) {
                node.onwheel = e => {
                    const v = this.view;
                    if (!v || (e.offsetX < v.gutter && node === trace && !e.ctrlKey)) return;
                    e.preventDefault();
                    this.zoom(e.deltaY < 0 ? .75 : 4/3,limit((e.offsetX - v.gutter) / v.width,0,1));
                };
                const cursorAt = x => this.cursors?.findIndex(t => {
                    const v = this.view;
                    return Math.abs(v.x(limit(t,v.left,v.left + v.span)) - x) <= 10;
                }) ?? -1;
                node.onpointerdown = e => {
                    const v = this.view;
                    if (!v || e.button !== 0) return;
                    node.setPointerCapture(e.pointerId);
                    this.drag = {x:e.offsetX, left:v.left, cursor:cursorAt(e.offsetX), moved:false};
                };
                node.onpointermove = e => {
                    const v = this.view;
                    if (!v) return;
                    const x = e.offsetX;
                    this.hover = node === trace ? {x,y:e.offsetY} : null;
                    node.style.cursor = cursorAt(x) >= 0 ? 'ew-resize' : x < v.gutter ? 'pointer' : this.drag ? 'grabbing' : 'grab';
                    const drag = this.drag;
                    if (drag && (drag.moved || Math.abs(x - drag.x) > 2)) {
                        drag.moved = true;
                        if (drag.cursor >= 0 && this.cursors) this.cursors[drag.cursor] = v.at(x);
                        else if (drag.x >= v.gutter) {
                            this.pan(drag.left - v.left + (drag.x - x) * v.span / v.width);
                        }
                    }
                    this.schedule(true);
                };
                node.onpointerup = e => {
                    const v = this.view;
                    if (v && this.drag && !this.drag.moved && node === trace) {
                        const key = v.keys[Math.floor((e.offsetY + $('scroll').scrollTop) / v.row)];
                        if (key?.startsWith('t')) {
                            const id = key.slice(1);
                            this.selected = this.selected === id ? null : id;
                            this.selectTab('tasks');
                            this.reveal = true;
                        }
                    }
                    this.drag = null;
                    this.schedule();
                };
                node.onlostpointercapture = () => { this.drag = null; };
                node.onpointerleave = () => { this.hover = null; this.schedule(true); };
            }
            $('plot').onpointermove = e => { this.plotX = e.offsetX; this.schedule(true); };
            $('plot').onpointerleave = () => { this.plotX = null; this.schedule(true); };
        }
        timeline() {
            const $ = this.$, d = this.data, parts = d.timeline;
            const viewport = $('scroll'), height = viewport.clientHeight;
            if (!height) return;
            const blank = !parts.length;
            $('empty').hidden = !blank;
            $('axis').style.visibility = blank ? 'hidden' : '';
            for (const id of ['measure','out','in','fit','follow']) $(id).disabled = blank;
            if (blank) {
                this.view = null;
                text($('empty'), d.frames ? '已收到快照，等待任务切换事件' : d.running ?
                    '等待 FreeRTOS 采集帧' : '连接设备并开始采集，或从数据来源打开录制文件');
                $('lanes').style.height = '100%';
                this.canvas('trace',viewport.clientWidth,height);
                this.canvas('axis',viewport.clientWidth,$('axis').clientHeight);
                $('measure').classList.remove('on');
                $('follow').classList.remove('on');
                text($('window'),'');
                text($('delta'),'');
                text($('hint'), d.frames ? '调度时间轴需在固件中启用任务切换跟踪' : '点击“采集库”查看 MCU 接入说明');
                return;
            }
            // 允许片段按结束顺序传入。多核及抢占场景的起止时间可能交错。
            let min = Infinity, max = -Infinity;
            // 句柄复用后让旧片段保留自己的名称和行。点击旧片段不能选中新任务。
            const names = new Map(), old = new Map();
            for (const item of parts) {
                if (!item.historical) continue;
                if (!old.has(item.id)) old.set(item.id,new Map());
                old.get(item.id).set(laneId(item),label(item));
            }
            for (const task of d.tasks) {
                for (const [key,name] of old.get(task.id) || []) names.set(key,name);
                names.set(laneId(task),label(task));
            }
            for (const item of parts) {
                min = Math.min(min,item.startUs);
                max = Math.max(max,item.endUs);
                const key = laneId(item);
                if (!names.has(key)) names.set(key,item.isr ? 'IRQ ' + item.id : label(item));
            }
            max = Math.max(min + 1,max);
            const keys = Array.from(names.keys()), count = keys.length;
            const indices = new Map(keys.map((k,i) => [k,i]));
            const row = limit(height / count,20,76);
            // 初始窗口按最近的片段密度选择，每段约 7 像素。手动缩放后保留用户的时间尺度。
            const target = limit(Math.round(viewport.clientWidth * .86 / 7),88,152);
            if (this.autoSpan && parts.length > target) {
                const starts = parts.map(p => p.startUs).sort((a,b) => b - a);
                this.span = Math.max(1,max - starts[target-1]);
                this.autoSpan = false;
            }
            const span = Math.min(max - min,this.span || max - min);
            const left = this.follow ? max - span : limit(this.left ?? min,min,max - span);
            this.left = left;
            $('lanes').style.height = Math.max(height,Math.floor(row * count)) + 'px';
            const total = viewport.clientWidth;
            const gutter = limit(Math.round(total * .14),114,192);
            const width = Math.max(1,total - gutter - 12);
            const x = t => gutter + (t - left) * width / span;
            const at = px => left + limit((px - gutter) / width,0,1) * span;
            this.view = {keys,row,height,min,max,span,left,gutter,width,x,at};
            const ruler = $('axis');
            ruler.style.width = total + 'px';
            const top = ruler.clientHeight, offset = viewport.scrollTop;
            const axis = this.canvas('axis',total,top);
            const chart = $('trace');
            chart.style.height = height + 'px';
            const c = this.canvas('trace',total,height);
            const theme = this.theme;
            c.fillStyle = theme.panel;
            c.fillRect(0,0,gutter,height);
            axis.fillStyle = theme.hint;
            axis.fillText('任务 / 中断',16,top/2);
            axis.fillStyle = theme.edge;
            axis.fillRect(gutter-1,0,1,top);
            c.fillStyle = theme.edge;
            c.fillRect(gutter-1,0,1,height);

            // 轴标签使用相对时间，避免长时间开机后相邻刻度的文本重叠。
            const divisions = limit(Math.floor(width / 104),3,16);
            axis.fillStyle = theme['chart-text'];
            const unit = span >= 1000000 ? 1000000 : span >= 1000 ? 1000 : 1;
            const suffix = unit === 1 ? ' µs' : unit === 1000 ? ' ms' : ' s';
            c.fillStyle = theme['chart-line'];
            for (let i = 0; i <= divisions; i++) {
                const px = Math.round(gutter + width * i / divisions);
                c.fillRect(px,0,1,height);
                axis.textAlign = !i ? 'left' : i === divisions ? 'right' : 'center';
                axis.fillText(i ? '+' + +(span * i / divisions / unit).toFixed(2) + suffix : '0' + suffix,
                    px + (i ? 0 : 6),top/2);
            }
            const yAt = key => row * indices.get(key) - offset;
            const selected = this.selected ? 't' + this.selected : '';
            const hoverKey = this.hover ? keys[Math.floor((this.hover.y + offset)/row)] : '';
            c.font = '12px ' + theme.ui;
            for (const key of keys) {
                const y = yAt(key);
                if (y + row < 0 || y > height) continue;
                if (key === selected || key === hoverKey) {
                    c.fillStyle = theme.chip;
                    c.globalAlpha = key === selected ? .72 : .4;
                    c.fillRect(0,y,total,row);
                    c.globalAlpha = 1;
                }
                c.fillStyle = theme['chart-line'];
                c.fillRect(0,Math.round(y+row)-1,total,1);
                c.fillStyle = this.color(key);
                c.beginPath(); c.arc(17,y+row/2,4,0,2*Math.PI); c.fill();
                c.fillStyle = key === selected ? theme.mint : theme['chart-ink'];
                const name = names.get(key);
                let short = name.slice(0,35);
                while (short.length > 1 && c.measureText(short).width > gutter-46) short = short.slice(0,-1);
                c.fillText(short + (name !== short ? '…' : ''),30,y+row/2);
            }
            let hint = '滚轮缩放  ·  拖动平移  ·  点击任务查看详情';
            if (this.cursors) hint = '拖动 A、B 游标测量  ·  实时测量可先冻结显示';
            if (hoverKey) hint = names.get(hoverKey) + '  ·  ' +
                (hoverKey[0] === 'i' ? '中断' : '#' + hoverKey.slice(1).split(':')[0]);
            const hoverTime = this.hover && this.hover.x >= gutter ? at(this.hover.x) : null;
            const bar = limit(Math.round(row * .52),11,25);
            c.font = '11px ' + theme.mono;
            c.save();
            c.beginPath();
            c.rect(gutter,0,width,height); c.clip();
            for (const item of parts) {
                if (item.endUs <= left || item.startUs >= left + span) continue;
                const key = laneId(item), y = yAt(key);
                if (y+row < 0 || y > height) continue;
                const start = Math.round(Math.max(gutter,x(item.startUs)));
                const end = Math.round(Math.min(gutter + width,x(item.endUs)));
                const size = Math.max(1,end-start);
                const hot = hoverKey === key && hoverTime != null && hoverTime >= item.startUs && hoverTime <= item.endUs;
                if (hot) hint = `${names.get(key)}  ·  核 ${item.core ?? '—'}  ·  ${time(item.startUs)} – ${time(item.endUs)}  ·  耗时 ${time(item.endUs-item.startUs)}`;
                c.globalAlpha = !selected || hot || selected === key ? 1 : .42;
                c.fillStyle = this.color(key);
                const y0 = Math.round(y+(row-bar)/2);
                if (size >= 8 && c.roundRect) {
                    c.beginPath(); c.roundRect(start,y0,size,bar,3); c.fill();
                } else c.fillRect(start,y0,size,bar);
                if (size >= 70) {
                    const value = time(item.endUs - item.startUs);
                    if (c.measureText(value).width < size-12) {
                        c.fillStyle = this.light && key[0] !== 'i' ? '#fff' : '#142031';
                        c.fillText(value,start+6,y+row/2);
                    }
                }
            }
            c.restore();
            if (hoverTime != null) {
                c.fillStyle = theme.hint; c.fillRect(this.hover.x,0,1,height);
            }
            // 游标固定在设备时间轴上。平移越界只将手柄停靠边缘，不能改动测量值。
            this.cursors?.forEach((t,i) => {
                const px = Math.round(x(limit(t,left,left+span)));
                axis.fillStyle = c.fillStyle = i ? theme.amber : theme.mint;
                if (t >= left && t <= left + span) c.fillRect(px,0,1.5,height);
                axis.fillRect(px-9,2,18,top-3);
                axis.textAlign = 'center';
                axis.fillStyle = !i && this.light ? '#fff' : '#172033';
                axis.fillText(i ? 'B' : 'A',px,top/2);
            });
            text($('hint'),hint);
            $('hint').title = hint;
            text($('window'),time(span));
            $('window').title = '设备时间 ' + time(left) + ' – ' + time(left + span);
            $('measure').classList.toggle('on',!!this.cursors);
            $('follow').classList.toggle('on',this.follow);
            $('in').disabled = span <= 1;
            $('out').disabled = span >= max - min;
            $('fit').disabled = span >= max - min && this.follow && !this.cursors;
            if (this.cursors) $('delta').title = 'A ' + time(this.cursors[0]) + ' · B ' + time(this.cursors[1]);
            text($('delta'), this.cursors ? 'Δ ' + time(Math.abs(this.cursors[0] - this.cursors[1])) : '');
        }
        trend() {
            const $ = this.$, key = this.metric, isCpu = key === 'cpu';
            for (const btn of this.root.querySelectorAll('[data-metric]')) btn.classList.toggle('on',btn.dataset.metric === key);
            const w = $('plot').clientWidth, h = $('plot').clientHeight;
            if (!w || !h) return;
            const c = this.canvas('plot',w,h);
            const theme = this.theme;
            const points = this.data.history.filter(p => p[key] != null);
            const fmt = isCpu ? cpu : bytes;
            $('plot-empty').hidden = !!points.length;
            if (!points.length) {
                text($('plot-empty'),isCpu ? '等待 CPU 统计' : '等待堆内存快照');
                text($('trend-stats'),isCpu ? '需启用运行时间统计' : '最低剩余 ' + bytes(this.data.heapMinFree));
                return;
            }
            const latest = points[points.length-1];
            const min = Math.min(...points.map(p => p[key]));
            const max = Math.max(...points.map(p => p[key]));
            const ceiling = isCpu ? 100 : Math.max(this.data.heapTotal || 0,max,1);
            const first = points[0].timeUs;
            const span = Math.max(1,latest.timeUs - first);
            const start = isCpu ? 42 : 78;
            const width = Math.max(1,w - start - 18), height = Math.max(1,h - 45);
            const x = p => start + width * (p.timeUs - first) / span;
            const y = p => 16 + height * (1 - p[key] / ceiling);
            const color = isCpu ? theme.mint : theme.success;
            c.fillStyle = theme['chart-text'];
            c.textAlign = 'right';
            const ticks = height > 132 ? 4 : 2;
            for (let i = 0; i <= ticks; i++) {
                const top = 16 + Math.round(i * height / ticks);
                c.fillStyle = theme['chart-line']; c.fillRect(start,top,width,1);
                c.fillStyle = theme['chart-text'];
                const value = ceiling * (1 - i / ticks);
                c.fillText(isCpu ? value + '%' : bytes(Math.round(value)),start - 7,top);
            }
            c.fillText('最新',start+width,h - 12);
            c.textAlign = 'left';
            if (points.length > 1) c.fillText('−' + time(span),start,h-12);
            c.beginPath();
            points.forEach(p => c.lineTo(x(p),y(p)));
            c.lineWidth = 1.7; c.strokeStyle = color; c.stroke();
            c.lineTo(x(latest),height+16); c.lineTo(start,height+16);
            const fill = c.createLinearGradient(0,16,0,height+16);
            fill.addColorStop(0,color); fill.addColorStop(1,'transparent');
            c.globalAlpha = .25; c.fillStyle = fill; c.fill(); c.globalAlpha = 1;
            let focus = latest;
            if (this.plotX != null) {
                focus = points.reduce((a,b) => Math.abs(x(a)-this.plotX) < Math.abs(x(b)-this.plotX) ? a : b);
                c.fillStyle = theme.hint; c.fillRect(x(focus),16,1,height);
            }
            c.fillStyle = color; c.beginPath(); c.arc(x(focus),y(focus),3.5,0,2*Math.PI); c.fill();
            const stats = this.plotX == null ? '最低 ' + fmt(min) + '  ·  最高 ' + fmt(max) :
                time(focus.timeUs) + '  ·  ' + fmt(focus[key]);
            text($('trend-stats'),stats);
        }
    };
})();
