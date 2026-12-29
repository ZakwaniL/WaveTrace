// 页面只负责排版和交互。工具表单与回放条共享当前窗口的会话和权限。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const groups = [
        ['本机配置', 'folder'], ['高级发送', 'send'], ['解析设置', 'layers'], ['信号分析', 'spectrum'],
        ['录制与回放', 'history'], ['开发工具箱', 'toolbox'], ['自动化测试', 'test'], ['连接设置', 'plug']
    ];
    const tools = {
        communicationTools: [
            ['mqtt','MQTT','radio','订阅 · 发布 · 服务端','客户端 · 本机服务器','Broker Mosquitto 订阅 发布 QoS TLS 服务端 主题树 服务器配置 保留消息'],
            ['http','HTTP 调试','http','请求 · 环境 · 集合','HTTP / HTTPS · 接口测试','Postman REST API curl JSON GET POST 接口 请求头 认证 收藏 批量运行 脚本'],
            ['tcp','TCP 调试','tcp','客户端 · 服务端','客户端 · 服务端 · 多连接'],
            ['udp','UDP 调试','udp','数据报 · 快速回复','数据报 · 端口绑定 · 快速回复'],
            ['ble','蓝牙 BLE','bluetooth','特征值读写 · 通知','GATT 服务 · 特征读写 · 通知'],
            ['ota','OTA 升级模拟','ota','升级清单 · 固件下载','本地 HTTP 固件服务','OTA 模拟服务器 Range SHA256'],
            ['bandwidth','带宽测试','bandwidth','上传 · 下载 · 双向','本机自测 · 局域网测速','网络带宽 TCP 吞吐量 速率'],
            ['netdiag','网络诊断','netdiag','解析 · 延迟 · 连通性','DNS · Ping · TCP','IP 地址 网卡 网络诊断']
        ],
        protocolTools: [
            ['relay','转换与转发','relay','数据转换 · 实时转发','通信数据桥接','串口 TCP UDP MQTT BLE HEX Base64 通信转发'],
            ['2-1','校验计算','shield','CRC · LRC 校验','CRC 参数 · LRC · 帧尾校验'],
            ['2-2','Modbus 调试','net','RTU · ASCII · TCP','RTU · ASCII · TCP · 轮询'],
            ['7-can','CAN 调试','can','CAN FD · 帧 ID','CAN FD · 位速率 · 帧 ID'],
            ['7-hid','USB HID','usb','设备枚举 · 报告 ID','设备枚举 · 报告 ID · 载荷'],
            ['serialRate','串口速率','speed','速率试算 · 实际测速','RS-485 · 波特率 · 轮询周期 · 实际测速','UART RS-232 RS-422 baud bps 吞吐量 位宽 线长 速率计算 传输耗时 应答延迟 缺帧 超时 串口占用']
        ],
        dataTools: [
            ['codec','编码解码','codec','Base64 · URL','文本 · HEX · URL 编码','UTF-8 表单 百分号 URL-safe'],
            ['timestamp','时间戳转换','clock','Unix · 本地时间','秒至纳秒 · 时区','毫秒 微秒 北京时间 UTC 日期'],
            ['regex','正则调试','regex','查找 · 分组 · 替换','正则表达式 · 捕获组','RegExp regex 正则表达式调试'],
            ['5-0','字节与位','binary','进制转换 · 字节序','进制 · 大小端 · 浮点 · 位域']
        ],
        hardwareTools: [
            ['5-1','硬件计算','bolt','PWM · ADC · 分压','PWM · UART · ADC · 分压 · RGB565'],
            ['5-2','点阵字库','dots','文字与图片取模','文字 · 图片取模 · 手绘 · 字库'],
            ['5-3','固件文件','folder','转换 · 合并 · 比对','转换 · 合并 · 差异 · ELF / MAP'],
            ['eda','元件库','eda','立创料号 · 库导出','立创料号 · BOM · EDA 导出','LCSC 嘉立创 EasyEDA KiCad Altium Designer Cadence AD OrCAD Allegro PCB STEP OBJ 库管理 物料 符号 封装 3D']
        ],
        debugTools: [
            ['4-0','录制与回放','history','WTR · CSV · BIN','WTR · CSV · BIN · 事件标记'],
            ['6-0','自动化测试','test','步骤编排 · 自动应答','步骤编排 · 自动应答 · 产测'],
            ['5-4','烧录与调试','chip','STM32 · ST-LINK','STM32 · ST-LINK · RTT / SWO'],
            ['5-5','总线分析','bus','UART · I²C · SPI · CAN','UART · I²C · SPI · CAN / DBC 解码','逻辑分析仪 数字采样 串行总线 I2C 游标 校验']
        ]
    };
    const analysis = [['波形分析','pulse'],['姿态映射','axis'],['频谱分析','spectrum']];
    const catalog = new Map(Object.values(tools).flat().map(([key,label,icon,summary,description,keywords = '']) => {
        const [group,section] = key.split('-');
        // 无分组编号的工具在网页内切换，其余工具由原生工作台返回表单。
        const route = section === undefined ? null : {group:Number(group),tab:Number(section) || 0};
        if (group === '7') route.source = section;
        return [key,{key,label,icon,summary,description,keywords,route}];
    }));
    const glyph = name => {
        const node = document.createElement('i');
        setIcon(node,name);
        return node;
    };
    const shortcuts = [
        ['新建会话', 'Ctrl N'], ['打开配置或录制', 'Ctrl O'], ['连接或断开', 'F5'],
        ['开始或停止录制', 'Ctrl R'], ['高级发送', 'Ctrl J'], ['搜索工具或报文', 'Ctrl F'],
        ['查看帮助', 'F1'], ['串口设置', 'Ctrl B'], ['清空数据', 'Ctrl Shift L'], ['双视图 / 波形 / 姿态 / 取模', 'Alt 1 – 4'], ['返回', 'Esc']
    ];

    window.Studio = class Studio {
        constructor(post, screen) {
            this.post = post;
            this.screen = screen;
            this.page = -1;
            this.backTo = 'terminal';
            const emit = obj => post('form', {epoch: this.epoch, ...obj});
            this.form = new FormView($('formContent'), emit);
            this.transport = new FormView($('transport'), emit);
            this.modal = new FormView($('sheetBody'), emit);
            $('back').onclick = () => screen(this.backTo);
            $('railToggle').onclick = () => {
                const collapsed = !this.railCollapsed;
                this.setRail(collapsed, true);
                post('options', {railCollapsed: collapsed});
            };
            $('openDevice').onclick = () => post('openDevice',{epoch:this.epoch,source:this.deviceSource});
            $('linkLog').onclick = () => post('options', {split: !this.split});
            $('dismiss').onclick = () => post('dismiss', {epoch: this.epoch});
            $('sheet').oncancel = e => {
                e.preventDefault();
                if (!$('dismiss').hidden) $('dismiss').click();
            };
            $('guide').querySelector('.close').onclick = () => $('guide').close();
            $('help').onclick = () => $('guide').showModal();
            for (const [name, keys] of shortcuts) {
                const label = document.createElement('span'), key = document.createElement('kbd');
                label.textContent = name;
                key.textContent = keys;
                $('shortcuts').append(label, key);
            }
            this.catalog();
        }

        openTool(key, keyword = '') {
            const tool = catalog.get(key);
            if (!tool) return;
            if (!tool.route) {
                this.keyword = '';
                return this.screen(key);
            }
            this.keyword = keyword;
            this.post('page', tool.route);
        }

        catalog() {
            const search = $('toolSearch');
            this.pins = [];
            this.pinButtons = new Map();
            const normalized = text => text.normalize('NFKC').toLowerCase().replace(/[\s-]+/g,'');
            for (const [id, entries] of Object.entries(tools)) {
                for (const [key] of entries) {
                    const {label, icon, summary, description, keywords, route} = catalog.get(key);
                    const card = document.createElement('div');
                    card.className = 'tool-card';
                    const open = document.createElement('button');
                    open.className = 'tool-open';
                    open.dataset.tool = key;
                    if (route) {
                        open.dataset.page = route.group;
                        open.dataset.tab = route.tab;
                    }
                    open.title = label + ' · ' + description;
                    card.dataset.search = normalized(open.title + ' ' + keywords + ' ' + summary);
                    const body = document.createElement('span'), info = document.createElement('small');
                    info.textContent = summary;
                    body.append(label,info);
                    open.append(glyph(icon),body);
                    open.onclick = () => this.openTool(key, normalized(search.value.trim()));
                    const pin = document.createElement('button');
                    pin.className = 'icon pin-tool';
                    pin.dataset.pin = key;
                    pin.append(glyph('pin'));
                    pin.onclick = () => {
                        const pins = this.pins.includes(key) ? this.pins.filter(id => id !== key) : [...this.pins,key];
                        this.setPins(pins);
                        this.post('options',{pins});
                        if (pins.includes(key)) $('pinList').lastElementChild.scrollIntoView({block:'nearest'});
                    };
                    this.pinButtons.set(key,pin);
                    card.append(open,pin);
                    $(id).append(card);
                }
            }
            this.setPins([]);
            this.bindPinOrder();
            search.oninput = () => {
                const query = normalized(search.value);
                let count = 0;
                for (const id of Object.keys(tools)) {
                    const cards = Array.from($(id).children);
                    for (const card of cards) {
                        card.hidden = !card.dataset.search.includes(query);
                        if (!card.hidden) ++count;
                    }
                    $(id).parentElement.hidden = cards.every(card => card.hidden);
                }
                $('toolCount').textContent = count + ' 项';
                $('noTools').hidden = count > 0;
                $('catalog').scrollTop = 0;
            };
            search.onkeydown = e => {
                if (e.isComposing) return;
                if (e.key === 'Enter') $('catalog').querySelector('.tool-card:not([hidden]) .tool-open')?.click();
                if (e.key === 'Escape' && search.value) {
                    e.stopPropagation();
                    search.value = '';
                    search.oninput();
                }
            };
            search.oninput();
        }

        setRail(collapsed, animate = false) {
            if (this.railCollapsed === collapsed) return;
            this.cancelPinDrag();
            this.railCollapsed = collapsed;
            const root = document.documentElement, toggle = $('railToggle');
            // 启动时直接恢复宽度，手动操作时再滑动。保留原按钮、焦点和滚动位置。
            root.classList.toggle('rail-animated', animate);
            root.classList.toggle('rail-collapsed', collapsed);
            toggle.setAttribute('aria-expanded', String(!collapsed));
            toggle.title = collapsed ? '展开侧栏' : '收起侧栏';
            toggle.setAttribute('aria-label', toggle.title);
        }

        setPins(values) {
            const pins = Array.from(new Set(values.filter(id => catalog.has(id))));
            const key = pins.join(',');
            if (key === this.pinKey) return;
            this.cancelPinDrag?.();
            this.pinKey = key;
            this.pins = pins;
            const list = $('pinList');
            for (const [id,b] of this.pinButtons) {
                const selected = pins.includes(id);
                b.setAttribute('aria-pressed',String(selected));
                b.title = (selected ? '取消固定 · ' : '固定到侧栏 · ') + catalog.get(id).label;
                b.setAttribute('aria-label',b.title);
            }
            const focused = list.contains(document.activeElement) && document.activeElement.dataset.tool;
            const top = list.scrollTop;
            list.replaceChildren(...pins.map(id => {
                const {label,icon} = catalog.get(id);
                const button = document.createElement('button');
                button.dataset.tool = id;
                button.title = label + wtKeys.label(' · 上下拖动排序，或按 Alt + ↑ / ↓');
                button.setAttribute('aria-label', label);
                button.setAttribute('aria-keyshortcuts','Alt+ArrowUp Alt+ArrowDown');
                const name = document.createElement('span');
                name.textContent = label;
                button.append(glyph(icon),name);
                button.onclick = () => this.openTool(id);
                return button;
            }));
            $('pinTitle').hidden = list.hidden = pins.length === 0;
            list.scrollTop = top;
            if (focused) list.querySelector('[data-tool="' + focused + '"]')?.focus({preventScroll:true});
            const view = $('panels').dataset.screen;
            if (view === 'studio' || catalog.has(view)) workbenchMotion.select(view,this.selection(view));
        }

        bindPinOrder() {
            const list = $('pinList');
            let drag = null, frame = 0, suppressClick = false;
            const index = button => Array.prototype.indexOf.call(list.children,button);
            const save = () => {
                this.pins = Array.from(list.children,button => button.dataset.tool);
                this.pinKey = this.pins.join(',');
                this.post('options',{pins:this.pins});
            };
            // 只移动相邻项，保留被拖动按钮的指针捕获、焦点和当前页面。
            const move = (button,to,animate = true) => {
                const from = index(button);
                if (to === from || to < 0 || to >= list.childElementCount) return false;
                const down = from < to, count = Math.abs(to-from);
                for (let i=0;i<count;++i) {
                    const neighbor = down ? button.nextElementSibling : button.previousElementSibling;
                    const before = neighbor.offsetTop;
                    if (down) button.before(neighbor);
                    else button.after(neighbor);
                    if (animate && !document.documentElement.classList.contains('still'))
                        neighbor.animate([{translate:'0 '+(before-neighbor.offsetTop)+'px'},{translate:'none'}],
                            {id:'pin-shift',duration:155,easing:'cubic-bezier(.22,.8,.27,1)'});
                }
                return true;
            };
            const preview = () => {
                const {button,y,grab} = drag;
                const box = list.getBoundingClientRect();
                const top = y-box.top+list.scrollTop-grab;
                const step = list.children[1].offsetTop-list.children[0].offsetTop;
                const limit = list.childElementCount-1;
                move(button,Math.max(0,Math.min(limit,Math.round(top/step))));
                const bounded = Math.max(0,Math.min(top,limit*step));
                button.style.setProperty('--pin-dy',(bounded-button.offsetTop)+'px');
            };
            const scroll = () => {
                frame = 0;
                const box = list.getBoundingClientRect();
                const delta = drag.y < box.top+28 ? drag.y-box.top-28 :
                    drag.y > box.bottom-28 ? drag.y-box.bottom+28 : 0;
                const old = list.scrollTop;
                list.scrollTop += Math.sign(delta)*Math.min(10,Math.ceil(Math.abs(delta)/4));
                if (old === list.scrollTop) return;
                preview();
                frame = requestAnimationFrame(scroll);
            };
            const finish = commit => {
                if (!drag) return;
                const {button,from,active,pointerId,scrollTop} = drag;
                drag = null;
                cancelAnimationFrame(frame);
                frame = 0;
                if (button.hasPointerCapture(pointerId)) button.releasePointerCapture(pointerId);
                if (!active) return;
                button.classList.remove('pin-drag');
                button.style.removeProperty('--pin-dy');
                if (!commit) {
                    for (const animation of list.getAnimations({subtree:true}))
                        if (animation.id === 'pin-shift') animation.cancel();
                    move(button,from,false);
                    list.scrollTop = scrollTop;
                } else if (index(button) !== from) save();
            };
            this.cancelPinDrag = () => finish(false);
            list.onpointerdown = e => {
                if (!e.isPrimary || e.button !== 0 || drag) return;
                suppressClick = false;
                const button = e.target.closest('button[data-tool]');
                if (!button || list.childElementCount < 2) return;
                button.setPointerCapture(e.pointerId);
                drag = {button,from:index(button),pointerId:e.pointerId,scrollTop:list.scrollTop,
                    start:e.clientY,grab:e.clientY-button.getBoundingClientRect().top};
            };
            list.onpointermove = e => {
                if (drag?.pointerId !== e.pointerId) return;
                if (!drag.active) {
                    if (Math.abs(e.clientY-drag.start)<6) return;
                    drag.active = suppressClick = true;
                    drag.button.classList.add('pin-drag');
                }
                drag.y = e.clientY;
                preview();
                if (!frame) frame = requestAnimationFrame(scroll);
            };
            list.onpointerup = e => {
                if (drag?.pointerId !== e.pointerId) return;
                const box = list.getBoundingClientRect();
                finish(e.clientX >= box.left && e.clientX <= box.right);
            };
            list.onlostpointercapture = list.onpointercancel = e => {
                if (drag?.pointerId === e.pointerId) finish(false);
            };
            list.addEventListener('click',e => {
                if (suppressClick && e.detail) {
                    e.preventDefault();
                    e.stopPropagation();
                }
            },true);
            list.onkeydown = e => {
                const button = e.target.closest('button[data-tool]');
                if (!button || drag || !e.altKey || e.ctrlKey || e.shiftKey || e.metaKey ||
                    !['ArrowUp','ArrowDown'].includes(e.key)) return;
                e.preventDefault();
                e.stopPropagation();
                if (move(button,index(button)+(e.key==='ArrowUp'?-1:1))) {
                    button.scrollIntoView({block:'nearest'});
                    save();
                }
            };
            window.addEventListener('keydown',e => {
                if (e.key !== 'Escape' || !drag?.active) return;
                e.preventDefault();
                e.stopPropagation();
                finish(false);
            },true);
            window.addEventListener('blur',this.cancelPinDrag);
            window.addEventListener('resize',this.cancelPinDrag);
        }

        selection(view = 'studio') {
            const key = view === 'studio' ? this.toolKey : view;
            if (catalog.has(key)) return $('pinList').querySelector('[data-tool="' + key + '"]') ||
                document.querySelector('nav [data-screen="tools"]');
            if (view === 'tools') return document.querySelector('nav [data-screen="tools"]');
            if (view === 'studio' && this.page === 0) return null;
            return document.querySelector('nav [data-screen="terminal"]');
        }

        calculators(body) {
            const find = node => node.kind === 'tabs' ? node : node.children?.map(find).find(Boolean);
            const tabs = find(body);
            if (!tabs) return;
            const values = [];
            const read = node => {
                if (node.kind === 'number') values.push(node.value);
                node.children?.forEach(read);
            };
            read(tabs);
            window.paintCalculator($('calculatorView'), tabs.index, values);
        }

        state(s) {
            if (typeof s.railCollapsed === 'boolean') this.setRail(s.railCollapsed);
            if (Array.isArray(s.pins)) this.setPins(s.pins);
            this.split = s.split;
            $('linkLog').classList.toggle('on', s.split);
            $('linkLog').setAttribute('aria-pressed', String(s.split));
            $('openDevice').textContent = s.active ? '断开连接' : '连接设备';
            this.replay = s.replay;
            this.active = s.active;
            $('openDevice').disabled = this.replay;
            this.layout();
        }

        layout() {
            const linked = this.page === 1 || (this.page === 3 && this.split);
            $('panels').classList.toggle('linked', !!linked);
            $('panels').dataset.group = this.page;
        }

        render(msg) {
            this.epoch = msg.epoch;
            const sheet = $('sheet');
            if (msg.modal) {
                $('sheetTitle').textContent = msg.title;
                $('dismiss').hidden = msg.locked;
                this.modal.render(msg.body);
                if (!sheet.open) {
                    document.querySelectorAll('dialog[open]').forEach(d => d.close());
                    sheet.showModal();
                    sheet.querySelector('input:not([disabled]),textarea')?.focus();
                }
                return;
            }
            if (sheet.open) {
                sheet.close();
                this.modal.clear();
            }
            $('transport').hidden = !msg.transport;
            if (msg.transport) this.transport.render(msg.transport);
            else this.transport.clear();

            // 离开实时仪表时，途中仍可能收到上一轮刷新。
            if (this.leaving && msg.page >= 0) return;
            const key = msg.page + '-' + (msg.page === 7 ? msg.deviceSource : msg.tab);
            const changed = this.page !== msg.page || this.tab !== msg.tab || this.deviceSource !== msg.deviceSource;
            this.deviceSource = msg.deviceSource;
            this.toolKey = catalog.has(key) ? key : null;
            this.page = msg.page;
            this.tab = msg.tab;
            this.layout();
            if (msg.page < 0) {
                this.leaving = false;
                if (changed) this.form.clear();
                return;
            }
            if (changed || $('panels').dataset.screen !== 'studio') {
                const previous = $('panels').dataset.screen;
                if (previous !== 'studio') this.backTo = previous;
                this.screen('studio', false);
                const tool = catalog.get(this.toolKey);
                const [title, icon] = tool ? [tool.label,tool.icon] :
                    (msg.page === 3 && analysis[msg.tab]) || groups[msg.page];
                $('studioName').textContent = title;
                setIcon($('studioIcon'), icon);
                $('studio').dataset.page = msg.page;
                $('studio').dataset.tab = msg.tab;
                $('deviceActions').hidden = msg.page !== 7;
                $('linkLog').hidden = msg.page !== 3;
                $('quickCheck').hidden = this.toolKey !== '2-1';
                $('studioScroll').scrollTop = 0;
            }
            this.form.render(msg.body);
            if (this.keyword) {
                const tabs = Array.from($('formContent').querySelectorAll('.f-tabs-nav button'));
                const match = tabs.find(b => b.textContent.normalize('NFKC').toLowerCase().includes(this.keyword));
                this.keyword = '';
                if (match && !match.classList.contains('on')) match.click();
            }
            const calculator = this.page === 5 && this.tab === 1;
            $('calculatorView').hidden = !calculator;
            if (calculator) this.calculators(msg.body);
        }
    };
})();
