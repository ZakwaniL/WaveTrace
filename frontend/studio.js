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
            ['mqtt','MQTT','radio','订阅 · 发布 · 服务端','客户端 · 本机服务器','订阅 发布 QoS TLS 主题树 服务器配置 保留消息 MQTT MQTT客户端'],
            ['http','HTTP 调试','http','请求 · 环境 · 集合','HTTP / HTTPS · 接口测试','Postman REST API curl JSON GET POST 接口 请求头 认证 收藏 批量运行 脚本 HTTP HTTPS HTTP调试'],
            ['tcp','TCP 调试','tcp','客户端 · 服务端','客户端 · 服务端 · 多连接','TCP TCP客户端 TCP服务端 TCP服务器'],
            ['udp','UDP 调试','udp','数据报 · 快速回复','数据报 · 端口绑定 · 快速回复','UDP'],
            ['ble','蓝牙 BLE','bluetooth','特征值读写 · 通知','GATT 服务 · 特征读写 · 通知'],
            ['2-2','Modbus 调试','net','主站 · 从站 · 统计','RTU · ASCII · TCP · 轮询 · 从站 · 寄存器 · 485','Modbus ModbusTCP ModbusRTU ModbusASCII 读写寄存器 主站 主机'],
            ['7-can','CAN 调试','can','CAN FD · 帧 ID','CAN FD · 位速率 · 帧 ID','CAN CANFD'],
            ['7-hid','USB HID','usb','设备枚举 · 报告 ID','设备枚举 · 报告 ID · 载荷','HID USBHID']
        ],
        protocolTools: [
            ['serialRate','串口速率','speed','速率试算 · 实际测速','RS-485 · 波特率 · 轮询周期 · 实际测速','UART RS-232 RS-422 baud bps 吞吐量 位宽 线长 速率计算 传输耗时 应答延迟 缺帧 超时 串口占用 串口 485 RS485 RS232 速率 串口速度 理论试算'],
            ['relay','转换与转发','relay','数据转换 · 实时转发','通信数据桥接','BLE Base64 通信转发 转发 串口转发 透传'],
            ['bandwidth','带宽测试','bandwidth','上传 · 下载 · 双向','本机自测 · 局域网测速','网络带宽 TCP 吞吐量 速率'],
            ['netdiag','网络诊断','netdiag','解析 · 延迟 · 连通性','DNS · Ping · TCP','IP 地址 网卡 网络诊断 ping ip DNS 网卡']
        ],
        dataTools: [
            ['5-0','字节与位','binary','进制转换 · 字节序','进制 · 大小端 · 浮点 · 位域','字节 二进制 十进制 十六进制 大端 小端 浮点数 进制转换'],
            ['codec','编码解码','codec','Base64 · URL','文本 · HEX · URL 编码','UTF-8 表单 百分号 URL-safe'],
            ['timestamp','时间戳转换','clock','Unix · 本地时间','秒至纳秒 · 时区','毫秒 微秒 北京时间 UTC 日期'],
            ['regex','正则调试','regex','查找 · 分组 · 替换','正则表达式 · 捕获组','RegExp regex 正则表达式调试']
        ],
        hardwareTools: [
            ['2-1','校验计算','shield','CRC · LRC 校验','CRC 参数 · LRC · 帧尾校验','校验和 CRC16 CRC32 MODBUSCRC CRC16MODBUS'],
            ['5-1','硬件计算','bolt','PWM · ADC · 分压','PWM · UART · ADC · 分压 · RGB565'],
            ['5-2','点阵字库','dots','文字与图片取模','文字 · 图片取模 · 手绘 · 字库','字模 取字模 字体 字库 图片取模 xfont bitmap'],
            ['eda','元件库','eda','立创料号 · 库导出','立创料号 · BOM · EDA 导出','LCSC 嘉立创 EasyEDA KiCad Altium Designer Cadence AD OrCAD Allegro PCB STEP OBJ 库管理 物料 符号 封装 3D']
        ],
        firmwareTools: [
            ['5-3','固件文件','folder','HEX · BIN · 合并比对','文件转换 · 合并 · 差异','HEX BIN HEX转BIN BIN转HEX 固件合并 固件比对 IntelHEX'],
            ['5-6','ELF / MAP 分析','elf','空间占用 · 地址定位','内存占用 · 地址反查','ELF MAP AXF RAM Flash 内存 地址定位 addr2line 符号 节表 分析空间占用'],
            ['5-4','STM32 烧录','chip','ST-LINK · 下载','STM32 固件烧录','STM32 烧录 STLINK 烧写 下载器'],
            ['ota','OTA 升级模拟','ota','升级清单 · 固件下载','本地 HTTP 固件服务','OTA 模拟服务器 Range SHA256']
        ],
        debugTools: [
            ['rtos','FreeRTOS 调试','rtos','任务 · 调度 · 内存','任务时间线 · 内核对象 · 故障','RTOS CPU 堆栈 任务切换 信号量 互斥锁 队列 定时器 中断 FreeRTOS WTRT OpenOCD'],
            ['4-0','录制与回放','history','WTR · CSV · BIN','WTR · CSV · BIN · 事件标记','录制 回放 WTR 分卷 事件标记'],
            ['5-7','RTT / SWO 日志','traceLog','TCP · 实时日志','调试器日志','RTT SWO JLink 调试日志'],
            ['5-5','总线分析','bus','UART · I²C · SPI · CAN','UART · I²C · SPI · CAN / DBC 解码','逻辑分析仪 数字采样 串行总线 I2C 游标 校验 SPI UART I2C 逻辑分析'],
            ['6-0','自动化测试','test','步骤编排 · 自动应答','步骤编排 · 自动应答 · 产测']
        ]
    };
    // 最窄一档只缩短侧栏标签。工具箱、键盘辅助和悬停提示仍显示全名。
    const shortLabels = new Map([
        ['rtos','FreeRTOS'],
        ['5-6','ELF / MAP'], ['5-7','RTT / SWO'], ['broker','MQTT 服务'],
        ['modbusSlave','从站模拟'], ['dbc','DBC 解码']
    ]);
    const analysis = [['波形分析','pulse'],['姿态映射','axis'],['频谱分析','spectrum']];
    const catalog = new Map(Object.entries(tools).flatMap(([family,entries]) =>
        entries.map(([key,label,icon,summary,description,keywords = '']) => {
            const [group,section] = key.split('-');
            // 无分组编号的工具在网页内切换，其余工具由原生工作台返回表单。
            const route = section === undefined ? null : {group:Number(group),tab:Number(section) || 0};
            if (group === '7') route.source = section;
            return [key,{key,family,label,icon,summary,description,keywords,route}];
        })));
    // 同一工具的子页共用现有连接、表单和草稿。图钉仅保存目标，不保存搜索词。
    const destinations = [
        ['broker','mqtt','MQTT 本机服务器','broker','本机服务器 本地服务器 本机服务 MQTT服务 服务端 MQTT服务器 MQTT服务端 broker mosquitto','mqServerMode'],
        ['liveRate','serialRate','实际测速','rateChart','串口测速 速率实测 通信测速 占用率 缺帧 应答延迟','rateLive'],
        ['modbusSlave','2-2','Modbus 从站','station','从站 从机 从站模拟 模拟从站 slave ModbusServer',1],
        ['modbusStats','2-2','站点统计','grid','Modbus统计 Modbus站点统计 轮询统计',2],
        ['library','eda','本地元件库','folder','本地库 本地元件 元件库目录','edaLocal'],
        ['pwm','5-1','PWM 定时器','pulse','定时器 PWM 预分频 PSC ARR 占空比',0],
        ['uartCalc','5-1','UART 分频','uartCalc','UART分频 串口分频 波特率误差',1],
        ['adc','5-1','ADC 换算','adc','ADC 模数转换 电压换算',2],
        ['divider','5-1','分压与上拉','resistor','分压 分压电阻 上拉 上拉电阻',3],
        ['rgb565','5-1','RGB565','palette','RGB RGB888 颜色转换',4],
        ['dbc','5-5','CAN / DBC 解码','layers','DBC DBC解码 CAN解码',1]
    ];
    for (const [key,parent,label,icon,keywords,target] of destinations) {
        const main = catalog.get(parent);
        const route = typeof target === 'number' ? {...main.route,subtab:target} : null;
        catalog.set(key,{key,parent,family:main.family,label,icon,summary:main.label,description:main.label,keywords,route,target});
    }
    const normalize = s => s.normalize('NFKC').toLowerCase().replace(/[\s·/_.-]+/g,'');
    // 完整名称或别名优于描述里的零散命中。例如「485」应优先打开串口速率。
    function rank(item, query) {
        if (!query) return item.parent ? 0 : 1;
        const label = normalize(item.label);
        if (label === query) return 100;
        const aliases = item.keywords.split(' ').filter(Boolean).map(normalize);
        if (aliases.includes(query)) return 90;
        if (label.startsWith(query)) return 80;
        if (label.includes(query)) return 70;
        if (aliases.some(word => word.includes(query))) return 60;
        if (!item.parent && [item.summary,item.description].some(s => normalize(s).includes(query))) return 40;
        return 0;
    }
    // 终端面板和弹窗仅用于快速定位，仍属于原页面，不在工具箱重复列出。
    const actions = [
        ['terminal','收发记录','terminal','终端','终端 串口终端 收发'],
        ['scope','实时波形','pulse','终端','示波器 波形 波形分析'],
        ['axis','三轴姿态','axis','终端','姿态 3D 姿态映射'],
        ['spectrum','频谱分析','spectrum','终端','FFT 频谱'],
        ['protocol','解析设置','layers','终端','串口解析 协议解析 解析规则'],
        ['sender','高级发送','send','终端','循环发送 定时发送 常用命令'],
        ['collection','HTTP 集合','folder','HTTP 调试','集合 批量运行 Postman集合'],
        ['history','HTTP 历史','history','HTTP 调试','历史 请求历史'],
        ['scripts','HTTP 脚本','test','HTTP 调试','脚本 请求前 响应后'],
        ['curl','导入 cURL','http','HTTP 调试','curl 复制curl']
    ].map(([key,label,icon,summary,keywords]) => ({key,label,icon,summary,description:'',keywords,action:true}));
    function matches(value, quick = false) {
        const query = normalize(value);
        const items = quick ? [...actions,...catalog.values()] : [...catalog.values()];
        const hits = items.map(item => ({item,score:rank(item,query)}))
            .filter(hit => hit.score).sort((a,b) => b.score - a.score);
        const results = hits.filter(hit => hits[0].score < 90 || hit.score >= 70).map(hit => hit.item);
        if (quick && hits[0]?.score >= 80) {
            const main = hits[0].item.key;
            for (const item of items)
                if (item.parent === main && !results.includes(item)) results.push(item);
        }
        return results;
    }
    const glyph = name => {
        const node = document.createElement('i');
        setIcon(node,name);
        return node;
    };
    const shortcuts = [
        ['快速打开工具', 'Ctrl K'], ['新建会话', 'Ctrl N'], ['打开配置或录制', 'Ctrl O'], ['连接或断开', 'F5'],
        ['开始或停止录制', 'Ctrl R'], ['高级发送', 'Ctrl J'], ['搜索工具或报文', 'Ctrl F'],
        ['查看帮助', 'F1'], ['串口设置', 'Ctrl B'], ['清空数据', 'Ctrl Shift L'], ['双视图 / 波形 / 姿态 / 取模', 'Alt 1 – 4'], ['返回', 'Esc']
    ];

    window.Studio = class Studio {
        constructor(post, screen, openAction) {
            this.openAction = openAction;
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

        openTool(key, direct = false) {
            const tool = catalog.get(key);
            if (!tool) return;
            const parent = tool.parent || key;
            // 两个入口都固定时，主入口返回主页。普通切换仍沿用上次选择。
            const home = !tool.parent && (direct || this.pins.some(id => catalog.get(id)?.parent === key));
            if (tool.route) {
                const reset = home && ['2-2','5-1','5-5'].includes(key);
                // 硬件计算首页就是 PWM。两者都固定时，沿用用户实际点击的入口。
                this.hardwareHome = reset && key === '5-1';
                this.post('page', reset ? {...tool.route,subtab:0} : tool.route);
                return;
            }
            const target = tool.target || (home && {mqtt:'mqClientMode',serialRate:'rateEstimate',eda:'edaCollection'}[key]);
            this.screen(parent);
            if (target && $(target).getAttribute('aria-pressed') !== 'true') $(target).click();
        }

        togglePin(key) {
            const pins = this.pins.includes(key) ? this.pins.filter(id => id !== key) : [...this.pins,key];
            this.setPins(pins);
            this.post('options',{pins});
            if (pins.includes(key)) $('pinList').lastElementChild.scrollIntoView({block:'nearest'});
        }

        updatePin(pin,key) {
            const selected = this.pins.includes(key);
            pin.dataset.pin = key;
            pin.setAttribute('aria-pressed',String(selected));
            pin.title = (selected ? '取消固定 · ' : '固定到侧栏 · ') + catalog.get(key).label;
            pin.setAttribute('aria-label',pin.title);
        }

        catalog() {
            const search = $('toolSearch');
            this.pins = [];
            this.pinButtons = new Map();
            const cards = new Map();
            for (const [id, entries] of Object.entries(tools)) {
                for (const [key] of entries) {
                    const card = document.createElement('div');
                    card.className = 'tool-card';
                    const open = document.createElement('button');
                    open.className = 'tool-open';
                    const body = document.createElement('span'), info = document.createElement('small');
                    const icon = glyph(catalog.get(key).icon);
                    open.append(icon,body);
                    open.onclick = () => this.openTool(open.dataset.tool, !!search.value.trim());
                    const pin = document.createElement('button');
                    pin.className = 'icon pin-tool';
                    pin.append(glyph('pin'));
                    pin.onclick = () => this.togglePin(pin.dataset.pin);
                    this.pinButtons.set(key,pin);
                    card.append(open,pin);
                    $(id).append(card);
                    cards.set(key, (item,first) => {
                        card.hidden = !item;
                        card.classList.toggle('first-hit',first);
                        if (!item || open.dataset.tool === item.key) return;
                        open.dataset.tool = item.key;
                        open.dataset.family = item.family;
                        if (item.route) {
                            open.dataset.page = item.route.group;
                            open.dataset.tab = item.route.tab;
                        }
                        open.title = item.label + ' · ' + item.description;
                        info.textContent = item.summary;
                        body.replaceChildren(item.label,info);
                        setIcon(icon,item.icon);
                        this.updatePin(pin,item.key);
                    });
                }
            }
            this.bindPinOrder();
            let firstKey;
            search.oninput = () => {
                const hits = new Map();
                for (const item of matches(search.value)) {
                    const key = item.parent || item.key;
                    if (!hits.has(key)) hits.set(key,item);
                }
                firstKey = hits.values().next().value?.key;
                for (const [key,update] of cards) update(hits.get(key),!!search.value.trim() && hits.get(key)?.key === firstKey);
                for (const id of Object.keys(tools))
                    $(id).parentElement.hidden = !$(id).querySelector('.tool-card:not([hidden])');
                $('toolCount').textContent = hits.size + ' 项';
                $('noTools').hidden = hits.size > 0;
                $('catalog').scrollTop = 0;
            };
            search.onkeydown = e => {
                if (e.isComposing || e.repeat) return;
                if (e.key === 'Enter' && firstKey) {
                    e.preventDefault();
                    this.openTool(firstKey,!!search.value.trim());
                }
                if (e.key === 'Escape' && search.value) {
                    e.preventDefault();
                    e.stopPropagation();
                    search.value = '';
                    search.oninput();
                }
            };
            search.oninput();
            this.setPins([]);
            this.quickOpen();
        }

        quickOpen() {
            const dialog = $('quickOpen'), input = $('quickSearch'), list = $('quickResults');
            let current = -1;
            const mark = index => {
                const rows = list.children;
                if (!rows.length) return;
                rows[current]?.classList.remove('current');
                current = (index + rows.length) % rows.length;
                rows[current].classList.add('current');
                $('quickStatus').textContent = rows[current].firstElementChild.innerText + ' ' + (current+1) + ' / ' + rows.length;
                rows[current].scrollIntoView({block:'nearest'});
            };
            const render = () => {
                const rows = [];
                const results = input.value.trim() ? matches(input.value,true) :
                    [...new Set([...this.pins.map(id => catalog.get(id)), ...catalog.values(), ...actions])];
                for (const {key,icon,label,summary,action} of results) {
                    const row = document.createElement('div'), open = document.createElement('button');
                    const name = document.createElement('strong'), hint = document.createElement('span');
                    name.textContent = label;
                    hint.textContent = summary;
                    open.dataset.jump = key;
                    if (!action) open.dataset.family = catalog.get(key).family;
                    open.append(glyph(icon),name,hint);
                    open.onclick = () => {
                        dialog.close();
                        if (action) this.openAction(key);
                        else this.openTool(key,!!input.value.trim());
                    };
                    row.append(open);
                    if (!action) {
                        const pin = document.createElement('button');
                        pin.className = 'icon pin-tool';
                        pin.append(glyph('pin'));
                        this.updatePin(pin,key);
                        pin.onclick = () => this.togglePin(key);
                        row.append(pin);
                    }
                    rows.push(row);
                }
                list.replaceChildren(...rows);
                $('quickEmpty').hidden = rows.length !== 0;
                $('quickStatus').textContent = '';
                list.scrollTop = 0;
                current = -1;
                mark(0);
            };
            $('quickLaunch').onclick = () => {
                if (document.querySelector('dialog[open]')) return;
                input.value = '';
                dialog.showModal();
                render();
                input.focus();
            };
            dialog.querySelector('.close').onclick = () => dialog.close();
            dialog.addEventListener('close',() => {
                if (dialog.open) return;
                input.value = '';
                list.replaceChildren();
            });
            input.oninput = render;
            input.onkeydown = e => {
                if (e.isComposing || e.keyCode === 229) return;
                if (e.key === 'ArrowDown' || e.key === 'ArrowUp') mark(current + (e.key === 'ArrowDown' ? 1 : -1));
                else if (e.key === 'Enter' && !e.repeat) list.children[current]?.firstElementChild.click();
                else return;
                e.preventDefault();
            };
        }

        refreshSelection() {
            const view = $('panels').dataset.screen;
            const target = this.selection(view);
            if (target !== document.querySelector('nav button.chosen')) workbenchMotion.select(view,target);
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
            for (const pin of this.pinButtons.values()) this.updatePin(pin,pin.dataset.pin);
            for (const pin of $('quickResults').querySelectorAll('[data-pin]')) this.updatePin(pin,pin.dataset.pin);
            const focused = list.contains(document.activeElement) && document.activeElement.dataset.tool;
            const top = list.scrollTop;
            list.replaceChildren(...pins.map(id => {
                const {label,icon,family} = catalog.get(id);
                const button = document.createElement('button');
                button.dataset.tool = id;
                button.dataset.family = family;
                button.title = label + wtKeys.label(' · 上下拖动排序，或按 Alt + ↑ / ↓');
                button.setAttribute('aria-label', label);
                button.setAttribute('aria-keyshortcuts','Alt+ArrowUp Alt+ArrowDown');
                const name = document.createElement('span');
                name.textContent = label;
                if (shortLabels.has(id)) name.dataset.short = shortLabels.get(id);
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
            const scroll = time => {
                frame = 0;
                const box = list.getBoundingClientRect();
                const delta = drag.y < box.top+28 ? drag.y-box.top-28 :
                    drag.y > box.bottom-28 ? drag.y-box.bottom+28 : 0;
                const old = list.scrollTop;
                // 按时间而非每帧固定距离滚动，长列表在低刷新率下也能快速拖到底。
                const elapsed = drag.lastFrame ? Math.min(64,time - drag.lastFrame) : 16;
                drag.lastFrame = time;
                const speed = Math.min(0.85, Math.abs(delta) * 0.031);
                if (delta) list.scrollTop += Math.sign(delta) * Math.max(1,Math.round(speed * elapsed));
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
            if (catalog.has(key)) {
                const selected = view === 'studio' ? this.activeTab : null;
                const subpage = destinations.find(([,parent,,,,target]) => parent === key &&
                    (typeof target === 'number' ? target === selected : $(target).getAttribute('aria-pressed') === 'true'));
                const pinned = id => $('pinList').querySelector('[data-tool="' + id + '"]');
                if (key === '5-1' && selected === 0 && this.hardwareHome && pinned(key)) return pinned(key);
                return (subpage && pinned(subpage[0])) || pinned(key) || document.querySelector('nav [data-screen="tools"]');
            }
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
            const tabIndex = node => node?.kind === 'tabs' ? node.index :
                node?.children?.map(tabIndex).find(i => Number.isInteger(i));
            this.activeTab = ['2-2','5-1','5-5'].includes(key) ? tabIndex(msg.body) : null;
            if (key !== '5-1' || this.activeTab !== 0) this.hardwareHome = false;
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
            if (this.activeTab != null) this.refreshSelection();
            const calculator = this.page === 5 && this.tab === 1;
            $('calculatorView').hidden = !calculator;
            if (calculator) this.calculators(msg.body);
        }
    };
})();
