// 离线浏览器回归。通过 WebView 消息替身验证 UI，不启动 Qt、不访问设备或系统剪贴板。
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const {chromium} = require('playwright');
const root = path.resolve(__dirname, '..');
const read = name => fs.readFileSync(path.join(root, name), 'utf8');

// 读取真实的内嵌顺序，避免独立测试页漏掉新增样式或代码。
function dashboard() {
    const qrc = read('native/resources.qrc').match(/<qresource prefix="\/frontend">([\s\S]+?)<\/qresource>/);
    assert(qrc, '未找到 /frontend 资源包');
    const files = new Map(Array.from(qrc[1].matchAll(/<file alias="([^"]+)">([^<]+)<\/file>/g),
        ([,alias,src]) => [alias, path.join(root, 'native', src)]));
    const resource = (name, encoding = 'utf8') => {
        assert(files.has(name), '缺少 Qt 资源 ' + name);
        return fs.readFileSync(files.get(name), encoding);
    };
    const cpp = read('native/app/dashboard.cpp').split('QString dashboardHtml()')[1].split('return html;')[0];
    const styles = Array.from(cpp.matchAll(/resource\("([^"]+\.css)"\)/g), m => m[1]);
    const scripts = Array.from(cpp.matchAll(/"([^"]+\.js)"/g), m => m[1]);
    assert(styles.length && scripts.includes('app.js'), '未找到原生资源清单');
    const inline = scripts.map(name => '<script>' + resource(name) + '</script>\n').join('');
    let html = resource('index.html')
        .replace('<!-- styles -->', () => '<style>' + styles.map(name => resource(name)).join('') + '</style>')
        .replace('<!-- scripts -->', () => inline);
    assert(html.length < 1048576, '超过 WebView 内嵌文档长度上限');
    console.log(styles.length + ' CSS, ' + scripts.length + ' JS, ' + html.length + ' UTF-16 units');
    return html;
}

const initial = {
    type:'state', active:false, ready:false, replay:false, recording:false, source:'serial',
    design:'mist', split:false, sidebar:true, raw:false, direction:'', search:'', display:'文本',
    encoding:'UTF-8', caption:'串口 UART', rx:0, tx:0, rate:0, mode:'auto', project:'离线测试',
    port:'', baud:115200, bits:8, parity:'N', stop:1, flow:'无'
};
const online = {active:true, ready:true, port:'COM42', caption:'COM42', rx:1024, tx:56, rate:2048};
const replay = {replay:true, active:false, ready:false, caption:'离线回放'};
const panel = (page, epoch, overrides = {}) =>
    ({type:'panel', epoch, page, tab:0, tabs:[], modal:false, ...overrides});
const area = {id:13, kind:'area', text:'hello', start:0};
const data = {
    type:'data', droppedSamples:0, droppedEvents:0,
    samples:[1,2,3].map(id => ({id, time:1780000000000 + 5000 * id,
                               values:{roll:id, pitch:2, yaw:3}})),
    events:[1,2,3].map(id => ({id, time:1780000000000 + 5000 * id, dir:'RX',
                               hex:'41 4' + id, text:'A' + String.fromCharCode(64+id), size:2}))
};
const tests = [];
const test = (name, run) => tests.push({name, run});

// 读取伪元素实际位移，不依赖动画经过第几帧或某个固定时长。
async function motionEnabled(loc, selector) {
    return loc(selector).evaluate(el => {
        const style = getComputedStyle(el, '::after');
        const times = style.transitionDuration.split(',').map(parseFloat);
        return style.transitionProperty.split(',').some((name, i) =>
            ['transform','all'].includes(name.trim()) && times[i % times.length] > 0);
    });
}
async function slidePosition(loc, selector, axis) {
    return loc(selector).evaluate((el, axis) => {
        const style = getComputedStyle(el, '::after');
        const transform = style.transform === 'none' ? new DOMMatrix() : new DOMMatrix(style.transform);
        return axis === 'x' ? transform.m41 : transform.m42;
    }, axis);
}
async function checkSlide(page, selector, axis, origin, sign) {
    await page.waitForFunction(({selector, axis, origin, sign}) => {
        const el = document.querySelector(selector);
        const style = getComputedStyle(el, '::after');
        if (['none','normal'].includes(style.content)) return false;
        const matrix = style.transform === 'none' ? new DOMMatrix() : new DOMMatrix(style.transform);
        const pos = axis === 'x' ? matrix.m41 : matrix.m42;
        return (pos - origin) * sign > 1 && !el.getAnimations({subtree:true}).some(animation =>
            animation.transitionProperty === 'transform' && animation.playState === 'running');
    }, {selector, axis, origin, sign});
}

test('启动直接显示工作台，波形和姿态并排，终端横跨下方', async ({view, loc, messages}) => {
    await view('desk');
    for (const selector of ['header .project','header #device','header #theme','header #connect',
        'body > nav','nav button[data-page="6"] + button[data-screen=mqtt]','#plot','#triad','#command'])
        assert(await loc(selector).isVisible(), selector);
    const [rail, scope, axis, terminal] = await Promise.all(['nav','#scope','#axis','#terminal'].map(s => loc(s).boundingBox()));
    assert(rail.height > rail.width && rail.x + rail.width <= scope.x + 1);
    assert(scope.x + scope.width <= axis.x + 1 && Math.abs(scope.y - axis.y) < 2);
    assert(terminal.y >= scope.y + scope.height - 1 && terminal.width >= scope.width + axis.width - 1);
    assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), 'desk');
    assert.equal(await loc('#log .line').count(), 0);
    assert(await loc('#channels').isDisabled());
    assert(await loc('#record').isDisabled());
    for (const type of ['send','transmit','record','connect']) assert.deepEqual(await messages(type), []);
});

test('侧栏滑块随页面选择上下移动，选中项保持唯一', async ({page, loc, nav}) => {
    assert(await motionEnabled(loc, 'nav'));
    for (const [name, sign] of [['terminal',1],['tools',1],['mqtt',1],['desk',-1]]) {
        const start = await slidePosition(loc, 'nav', 'y');
        await nav(name);
        assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), name);
        await checkSlide(page, 'nav', 'y', start, sign);
    }
});

test('按下按钮有视觉反馈，松开只触发一次操作', async ({loc, page, messages}) => {
    const button = loc('header #newSession');
    await button.hover();
    const rest = await button.evaluate(el => {
        const css = getComputedStyle(el);
        return [css.transform, css.scale, css.translate];
    });
    await page.mouse.down();
    try {
        await page.waitForFunction(rest => {
            const css = getComputedStyle(document.getElementById('newSession'));
            return [css.transform, css.scale, css.translate].some((value, i) => value !== rest[i]);
        }, rest);
        assert.deepEqual(await messages('newSession'), []);
    } finally {
        await page.mouse.up();
    }
    assert.deepEqual(await messages('newSession'), [{type:'newSession'}]);
});

test('终端文本、HEX 和 DEC 滑块与数据格式同步', async ({page, loc, messages, emit}) => {
    const selector = '#terminal .switch';
    assert(await motionEnabled(loc, selector));
    await emit(data);
    for (const [id, format, value, sign] of [
        ['asHex','HEX','41 41',1], ['asDec','DEC','65 65',1], ['asText','文本','AA',-1]
    ]) {
        const start = await slidePosition(loc, selector, 'x');
        await loc('#' + id).click();
        assert.equal(await loc(selector + ' button.on').getAttribute('id'), id);
        assert.equal((await messages('options')).at(-1)?.display, format);
        assert.equal(await loc('#frame-1 .payload').textContent(), value);
        await checkSlide(page, selector, 'x', start, sign);
    }
});

test('手动关闭动效及系统减少动态效果，切换功能仍可用', async ({page, loc, nav}) => {
    const verify = async enabled => {
        await loc(enabled ? 'html:not(.still)' : 'html.still').waitFor();
        assert.equal(await loc('#motion').isChecked(), enabled);
        for (const selector of ['nav','#terminal .switch'])
            assert.equal(await motionEnabled(loc, selector), enabled, selector);
    };
    await loc('#theme').click();
    await verify(true);
    await loc('#motion').uncheck();
    await verify(false);
    await loc('#motion').check();
    await verify(true);
    await page.keyboard.press('Escape');
    await page.emulateMedia({reducedMotion:'reduce'});
    await verify(false);
    await nav('terminal');
    await loc('#asHex').click();
    assert.equal(await loc('#terminal .switch button.on').getAttribute('id'), 'asHex');
    await page.emulateMedia({reducedMotion:'no-preference'});
    await verify(true);
});

test('工作台区分空闲、等待、已连接、断开留存与回放', async ({loc, emit, state, messages}) => {
    assert.equal(await loc('#status').textContent(), '设备离线');
    assert.equal(await loc('header #project').textContent(), initial.project);
    await state({active:true});
    assert.equal(await loc('#status').textContent(), '等待连接');
    assert(await loc('#plotHint').isVisible());
    await state(online);
    assert.match(await loc('header #caption').textContent(), /COM42/);
    assert.equal(await loc('#status').textContent(), '已连接');
    assert(await loc('#device .led.live').isVisible());
    await emit(data);
    assert(await loc('#plotHint').isHidden());
    await loc('#connect').click();
    assert.deepEqual(await messages('disconnect'), [{type:'disconnect'}]);
    await state(initial);
    assert(await loc('#plotHint').isHidden(), '已接收的数据应在断开后保留');
    assert.equal(await loc('#log .line').count(), 3);
    await emit({type:'reset'});
    assert(await loc('#plotHint').isVisible());
    await state(replay);
    assert.equal(await loc('#status').textContent(), '只读回放');
    await loc('#connect').click();
    assert.equal((await messages('page')).at(-1).group, 4);
    assert.deepEqual(await messages('connect'), []);
});

test('切换外观保留采样、选中帧与输入内容', async ({page, loc, nav, state, emit, messages}) => {
    await state(online);
    await nav('desk');
    await emit(data);
    await loc('#frame-2').click();
    await loc('#command').fill('pending');
    const canvas = await loc('#plot').elementHandle();
    for (const design of ['night', 'mist']) {
        await loc('#theme').press('Enter');
        assert(await loc('#designOptions [aria-pressed=true]').evaluate(el => el === document.activeElement));
        await loc('[data-choice="' + design + '"]').press('Enter');
        assert.equal(await loc('html').getAttribute('data-design'), design);
        assert.equal((await messages('options')).at(-1)?.design, design);
        await state({design});
        assert(await page.evaluate(node => node === document.querySelector('#plot'), canvas));
        assert(await loc('#frame-2.selected').isVisible());
        assert(await loc('#realtime').isVisible());
        assert.equal(await loc('#command').inputValue(), 'pending');
    }
});

test('握手、顶部设备入口、连接弹窗和波特率校验', async ({view, loc, messages, emit, state, page}) => {
    await view('desk');
    await loc('#device').click();
    assert(await loc('#connection').isVisible());
    await page.keyboard.press('Escape');
    await loc('#connect').click();
    assert.equal((await messages('ports')).length, 2);
    await emit({type:'ports', ports:[]});
    assert(await loc('#openSerial').isDisabled());
    await emit({type:'ports', ports:['COM42']});
    await loc('#port').selectOption('COM42');
    const presets = loc('#quickBaud select');
    assert.equal(await presets.locator('option').count(), 10);
    await presets.selectOption('2400');
    assert.equal(await loc('#baud').inputValue(), '2400');
    await presets.selectOption('921600');
    assert.equal(await loc('#baud').inputValue(), '921600');
    await loc('#baud').fill('74880');
    assert.equal(await presets.inputValue(), '');
    assert(await loc('#openSerial').isEnabled());
    await loc('#baud').fill('49');
    assert(await loc('#openSerial').isDisabled());
    await loc('#baud').fill('115200');
    await loc('#openSerial').click();
    assert.deepEqual(await messages('connect'), [{type:'connect', port:'COM42', baud:115200,
        bits:8, parity:'N', stop:1, flow:'无'}]);
    await state(online);
    assert(await loc('#connection').isHidden());
    assert(await loc('#record').isEnabled());
    await loc('#connect').click();
    assert.equal((await messages('disconnect')).length, 1);
});

test('终端快捷键只发送一次，错误输入与离线状态禁止发送', async ({nav, loc, state, messages}) => {
    await nav('terminal');
    const input = loc('#command');
    await input.fill('AT');
    assert(await loc('#send').isDisabled());
    await input.press('Control+Enter');
    assert.deepEqual(await messages('send'), []);
    await state(online);
    await input.press('Control+Enter');
    await loc('#format').selectOption('dec');
    await input.fill('1 256');
    await input.press('Control+Enter');
    await loc('#format').selectOption('hex');
    await input.fill('DE AD B');
    await input.press('Control+Enter');
    assert.deepEqual(await messages('send'), [{type:'send', text:'AT', hex:false, dec:false, ending:0}]);
    assert.deepEqual(await messages('transmit'), []);
});

test('HEX 切换后可输入完整的 32 KiB 数据，行尾计入长度', async ({nav, page, loc, state, messages}) => {
    await state(online);
    await nav('terminal');
    await loc('#format').selectOption('hex');
    const input = loc('#command');
    const hex = Array(32768).fill('0xAA').join(' ');
    await input.focus();
    await page.keyboard.insertText(hex); // 经过 Chromium 的 maxlength，不直接赋 value。
    assert.equal((await input.inputValue()).length, hex.length, '浏览器截断了合法 HEX 文本');
    await input.press('Control+Enter');
    await loc('#ending').selectOption({index:1});
    await input.press('Control+Enter');
    const sends = await messages('send');
    assert.equal(sends.length, 1);
    assert(sends[0].hex && sends[0].text === hex);
});

test('超长 HEX 粘贴整体拒绝，计入选区和行尾', async ({nav, loc, state, messages}) => {
    await state(online);
    await nav('terminal');
    await loc('#format').selectOption('hex');
    const command = loc('#command');
    await command.fill('AB');
    // 合成事件不写入剪贴板，只检查浏览器的默认插入动作是否被取消。
    const paste = (text, replace) => command.evaluate((input, args) => {
        if (args.replace) input.select();
        else input.setSelectionRange(input.value.length, input.value.length);
        const clipboardData = new DataTransfer();
        clipboardData.setData('text/plain', args.text);
        return input.dispatchEvent(new ClipboardEvent('paste', {clipboardData, cancelable:true, bubbles:true}));
    }, {text, replace});
    const max = Array(32768).fill('0xAA').join(' ');
    assert.equal(await paste(max, false), false);
    assert(await loc('#toast.error').isVisible());
    assert.equal(await paste(max, true), true);
    assert.equal(await paste('AA'.repeat(32769), true), false);
    await loc('#ending').selectOption({index:1});
    assert.equal(await paste(max, true), false);
    assert.equal(await command.inputValue(), 'AB');
    assert.deepEqual(await messages('send'), []);
});

test('高级发送不被筛选框的 Ctrl+Enter 误触发', async ({nav, page, view, loc, emit, messages, state}) => {
    await state(online);
    await nav('terminal');
    await page.keyboard.press('Control+j');
    assert.equal((await messages('page')).at(-1)?.group, 1);
    await emit(panel(1, 2, {body:area}));
    await view('studio');
    const editor = loc('#formContent textarea');
    await editor.fill('AT+TEST');
    await editor.press('Control+Enter');
    assert.equal((await messages('transmit')).length, 1);
    const form = (await messages('form')).find(m => m.op === 'set');
    assert(form?.epoch === 2 && form.id === 13 && form.value === 'AT+TEST');
    await loc('#search').fill('abc');
    await loc('#search').press('Control+Enter');
    assert.equal((await messages('transmit')).length, 1, '筛选框额外发出了 transmit');
    await state(replay);
    await editor.press('Control+Enter');
    assert.equal((await messages('transmit')).length, 1, '回放页仍发出 transmit');
});

test('只读回放、回放条操作和退出恢复', async ({nav, loc, emit, state, messages, page}) => {
    await state(online);
    await nav('terminal');
    await loc('#command').fill('AT');
    await state(replay);
    await emit(panel(-1, 2, {transport:{id:24, kind:'slider', min:0, max:100, value:10, step:1}}));
    for (const id of ['record','send','command','mode','format','ending']) assert(await loc('#'+id).isDisabled(), id);
    await loc('#transport input').press('ArrowRight');
    const release = (await messages('form')).find(m => m.op === 'release');
    assert(release?.id === 24 && release.epoch === 2 && release.value === 11);
    await page.keyboard.press('Control+Shift+l');
    assert(await loc('#clearAll').isHidden());
    await loc('#connect').click();
    assert.equal((await messages('page')).at(-1)?.group, 4);
    assert(await loc('#connection').isHidden());
    await emit(panel(-1, 3));
    await state({replay:false});
    assert(await loc('#transport').isHidden());
    assert(await loc('#command').isEnabled());
    assert(await loc('#send').isDisabled());
    await state(online);
    assert(await loc('#send').isEnabled());
});

test('采样、姿态、终端选帧、重置', async ({nav, emit, loc, state}) => {
    await state(online);
    await nav('desk');
    await emit(data);
    assert.equal(await loc('#log .line').count(), 3);
    assert.match(await loc('#roll').textContent(), /3\.00/);
    await loc('#frame-2').click();
    assert(await loc('#realtime').isVisible());
    assert.equal(await loc('#frame-2').getAttribute('aria-selected'), 'true');
    await loc('#realtime').click();
    await loc('#follow').click();
    await emit({type:'reset'});
    assert.equal(await loc('#log .line').count(), 0);
    assert(await loc('#plotHint').isVisible());
    assert(await loc('#axisZero').isDisabled());
});

test('单独波形页首次触控点选可见报文', async ({nav, emit, loc, state}) => {
    await state(online);
    await nav('scope');
    await emit(data);
    await loc('#plot').tap();
    await loc('#frame-2.selected').waitFor({state:'visible'});
});

test('单独终端页选帧可见对应波形', async ({nav, emit, loc, state}) => {
    await state(online);
    await nav('terminal');
    await emit(data);
    await loc('#frame-2').click();
    await loc('#realtime').waitFor({state:'visible'});
    assert(await loc('#plot').isVisible());
});

test('双击报文打开详情，双击波形恢复实时，不意外切换视图', async ({nav, emit, state, loc, page}) => {
    await state(online);
    await nav('terminal');
    await emit(data);
    await loc('#frame-2').dblclick();
    await loc('#details').waitFor({state:'visible'});
    await page.waitForTimeout(380);
    assert(await loc('#panels[data-screen=terminal]').isVisible());
    await page.keyboard.press('Escape');
    await nav('scope');
    await loc('#plot').dblclick();
    await page.waitForTimeout(380);
    assert(await loc('#panels[data-screen=scope]').isVisible());
    assert(await loc('#realtime').isHidden());
});

test('切换协议时释放旧通道且保留终端记录', async ({nav, emit, state, loc}) => {
    await state(online);
    await nav('desk');
    const values = Object.fromEntries(Array.from({length:16}, (_, i) => ['CH' + i, i]));
    await emit({...data, samples:[{id:1, time:1780000000000, values}]});
    assert.equal(await loc('#channelList label').count(), 16);
    await state({mode:'power'});
    await emit({...data, events:[], samples:[{id:4, time:1780000121000, values:{voltage:3.3}}]});
    assert.match(await loc('#legend').textContent(), /voltage/);
    assert.equal(await loc('#log .line').count(), 3);
});

test('键盘切页、焦点、菜单退出和快捷键', async ({loc, page, view, messages}) => {
    const key = value => page.keyboard.press(value);
    const focused = sel => loc(sel).evaluate(el => document.activeElement === el);
    for (const [index, screen] of ['terminal','scope','axis'].entries()) {
        await key('Alt+' + (index + 1));
        await view(screen);
        assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), screen);
    }
    await loc('#theme').press('Enter');
    assert(await focused('#designOptions [aria-pressed=true]'));
    await key('Escape');
    assert(await focused('#theme'));
    assert(await loc('#designMenu').isHidden());
    await view('axis');
    await key('Control+f');
    await view('terminal');
    assert(await focused('#search'));
    await key('Escape');
    await view('desk');
    await key('F5');
    assert(await loc('#connection').isVisible());
    await key('Escape');
    await key('Alt+4');
    await key('Control+b');
    assert.deepEqual(await messages('page'), [{type:'page',group:5,tab:2}, {type:'page',group:7,tab:0}]);
});

test('顶部配置和侧栏工具入口仅触发各自的目标操作', async ({loc, messages}) => {
    await loc('header .project').click();
    const expected = [{type:'page', group:0, tab:0}];
    for (const group of [3,2,4,6]) {
        await loc('nav [data-page="' + group + '"]').click();
        expected.push({type:'page', group, tab:0});
    }
    assert.deepEqual(await messages('page'), expected);
    assert.deepEqual(await messages('ports'), []);
    assert.deepEqual(await messages('connect'), []);
});

test('工具目录每个入口请求正确的原生页面与标签', async ({nav, loc, messages}) => {
    await nav('tools');
    const groups = [
        [2, ['协议编辑器','校验计算','Modbus 调试']],
        [3, ['实时波形','三轴姿态','仪表盘','频谱分析']],
        [4, ['录制与回放']],
        [6, ['自动化测试']],
        [5, ['字节与位','硬件计算','点阵字库','固件文件','烧录与调试','总线分析']]
    ];
    const expected = [];
    for (const [group, tools] of groups) {
        for (const [tab, label] of tools.entries()) {
            await loc('#catalog button').filter({hasText:label}).click();
            expected.push({type:'page', group, tab});
        }
    }
    const nativeCount = await loc('#catalog button').evaluateAll(buttons =>
        buttons.filter(b => /^\d+$/.test(b.dataset.page)).length);
    assert.equal(nativeCount, expected.length);
    assert.deepEqual(await messages('page'), expected);
});

test('工具检索、协议跳转、返回、校验结果', async ({nav, emit, loc, view, page, messages}) => {
    await nav('tools');
    await page.keyboard.press('Control+f');
    assert(await loc('#toolSearch').evaluate(el => document.activeElement === el));
    await loc('#toolSearch').fill('WT_no_match_141');
    assert(await loc('#noTools').isVisible());
    await loc('#toolSearch').press('Escape');
    await view('tools');
    await loc('#toolSearch').fill('ＭｏｄＢｕｓ');
    assert.equal(await loc('#catalog button:visible').count(), 1);
    await loc('#toolSearch').press('Enter');
    assert.deepEqual((await messages('page')).at(-1), {type:'page', group:2, tab:2});
    await emit(panel(2, 2, {tab:2, tabs:['协议','校验','Modbus'], body:{id:14, kind:'label', text:'Modbus RTU'}}));
    await view('studio');
    await loc('#back').click();
    assert.equal((await messages('page')).at(-1)?.group, -1);
    await emit(panel(-1, 3));
    await view('tools');
    await loc('#bytes').fill('01 03 00 00 00 0A');
    await loc('#calc').click();
    assert.equal((await messages('crc')).at(-1)?.hex, '01 03 00 00 00 0A');
    await emit({type:'crc', size:6, crc16:'C5 CD', crc32:'mock', lrc:'F2'});
    assert.equal(await loc('#crc16').textContent(), 'C5 CD');
});

test('帮助、清空确认、原生模态表单与快捷键隔离', async ({page, emit, loc, messages}) => {
    await page.keyboard.press('F1');
    assert(await loc('#guide').isVisible());
    await page.keyboard.press('Control+o');
    assert.deepEqual(await messages('open'), []);
    await loc('#guide .close').click();
    await page.keyboard.press('Control+Shift+l');
    await loc('#confirmClear').click();
    assert.equal((await messages('clear')).length, 1);
    await emit(panel(-1, 5, {modal:true, title:'验证窗口', body:{id:41, kind:'input', text:''}}));
    await loc('#sheetBody input').fill('sample');
    await page.keyboard.press('Escape');
    assert.deepEqual(await messages('dismiss'), [{type:'dismiss', epoch:5}]);
    await emit(panel(-1, 6));
    assert(await loc('#sheet').isHidden());
});

// 原生窗口最小尺寸 1000 × 660，额外覆盖常见笔记本、桌面和全高清分辨率。
for (const [width, height] of [[1000,660],[1280,720],[1440,900],[1920,1080]]) {
    test('视口 ' + width + ' × ' + height + ' 的导航和主要控件可操作', async ({page, nav, state, loc, emit}) => {
        await page.emulateMedia({reducedMotion:'reduce'});
        await loc('html.still').waitFor();
        await page.setViewportSize({width, height});
        await page.evaluate(() => document.fonts.ready);
        const reachable = async selectors => {
            const missed = await page.evaluate(selectors => selectors.filter(selector => {
                const button = document.querySelector(selector);
                if (!button) return true;
                const r = button.getBoundingClientRect();
                if (!r.width || !r.height || r.x < -1 || r.y < -1 ||
                    r.right > innerWidth + 1 || r.bottom > innerHeight + 1) return true;
                const hit = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2);
                return !button.contains(hit);
            }), selectors);
            assert.deepEqual(missed, [], '控件被裁剪或遮挡 ' + missed.join(', '));
        };
        await reachable(['header .project','#theme','#connect','nav button.chosen','#chooseDevice']);
        await state(online);
        await emit(data);
        await reachable(['#connect','#record','#hold','#plot','#triad']);
        for (const [screen, controls] of [
            ['desk', ['#hold','#axisHome','#search','#command','#send']],
            ['terminal', ['#format','#command','#send','#advanced','#search']],
            ['scope', ['#hold','#duration','#channels']],
            ['axis', ['#axisHome','#axisZero']],
            ['tools', ['#toolSearch','#bytes','#calc']]
        ]) {
            await nav(screen);
            await reachable(['nav button.chosen','#connect','#theme',...controls]);
        }
    });
}

const mqttDefaults = {
    broker:'localhost', port:1883, tls:false, version:'3.1.1', username:'', clientId:'', keepAlive:60,
    topic:'board/tx', qos:0, subscriptions:[{topic:'board/+/temp', qos:1, state:'idle'}]
};
test('MQTT 连接、TLS 端口、密码清空及独立会话保护', async ({loc, nav, state, messages}) => {
    await state({mqtt:mqttDefaults});
    await nav('mqtt');
    await loc('#mqConnect').click();
    await loc('#mqTLS').selectOption('tls');
    assert.equal(await loc('#mqPort').inputValue(), '8883');
    await loc('#mqProtocol').selectOption('5.0');
    await loc('#mqPassword').fill('test-value');
    await loc('#mqForm [type=submit]').click();
    await loc('#mqSetup').waitFor({state:'hidden'});
    await loc('#mqPassword').evaluate(el => new Promise(resolve => requestAnimationFrame(resolve)));
    assert.equal(await loc('#mqPassword').inputValue(), '');
    const [msg] = await messages('mqtt');
    assert.equal(msg.action, 'connect');
    assert.equal(msg.config.version, '5.0');
    assert.equal(msg.config.port, 8883);
    await state(online);
    assert(await loc('#mqConnect').isDisabled());
    assert(await loc('#mqPublish').isDisabled());
    await state(replay);
    assert(await loc('#mqAdd').isDisabled());
    assert(await loc('#mqConnect').isDisabled());
});
test('MQTT 通配符、订阅、筛选、载入与取消订阅', async ({loc, nav, state, messages, emit, page}) => {
    await state({mqtt:mqttDefaults, source:'mqtt', active:true, ready:true});
    await nav('tools');
    await loc('#toolSearch').fill('MQTT');
    await loc('#toolSearch').press('Enter');
    assert(await loc('#mqtt').isVisible());
    await loc('#mqAdd').click();
    await loc('#mqFilter').fill('a/#/b');
    await loc('#mqFilter').press('Enter');
    assert.deepEqual(await messages('mqtt'), []);
    await loc('#mqFilter').fill('sensor/#');
    await loc('#mqSubQos').selectOption('2');
    await loc('#mqFilter').press('Enter');
    assert.deepEqual((await messages('mqtt'))[0], {type:'mqtt',action:'subscribe',topic:'sensor/#',qos:2});
    const message = (topic, data) => ({topic, dir:'RX', time:123400, size:Buffer.byteLength(data),
        payload:Buffer.from(data).toString('base64')});
    await emit({type:'mqttData', skipped:0, items:[message('board/A/temp','{"温度":22}'),
        message('board/A/out/temp','<img src=x>'),message('board/B/temp','28')]});
    assert.equal(await loc('.mq-message').count(), 3);
    assert.equal(await loc('#mqFeed img').count(), 0);
    await loc('.mq-filter').nth(1).click();
    assert.equal(await loc('.mq-message').count(), 2);
    await page.keyboard.press('Control+f');
    await page.keyboard.type('board/a');
    assert.equal(await loc('.mq-message').count(), 1);
    await loc('.mq-meta button').click();
    assert.equal(await loc('#mqPayload').inputValue(), '{"温度":22}');
    assert.equal((await messages('mqtt')).length,1);
    await loc('.mq-topic .icon').click();
    assert.deepEqual((await messages('mqtt'))[1],{type:'mqtt',action:'unsubscribe',topic:'board/+/temp'});
    await loc('#mqClear').click();
    assert.equal(await loc('.mq-message').count(),0);
});
test('MQTT 发布 JSON、HEX、QoS、Retain 及回放隔离', async ({loc, nav, state, messages}) => {
    await state({mqtt:mqttDefaults, source:'mqtt', active:true, ready:true});
    await nav('mqtt');
    const payload = loc('#mqPayload');
    await loc('#mqFormat').selectOption('json');
    await payload.fill('{bad json}');
    assert(await loc('#mqPublish').isDisabled());
    await payload.fill('{"on":true}');
    await loc('#mqQos').selectOption('1');
    await loc('#mqRetain').check();
    await payload.press('Control+Enter');
    assert.deepEqual(await messages('mqtt'), [{type:'mqtt',action:'publish',topic:'board/tx',
        payload:'{"on":true}',format:'json',qos:1,retain:true}]);
    await loc('#mqTopic').fill('a/+');
    assert(await loc('#mqPublish').isDisabled());
    await loc('#mqTopic').fill('a/b');
    await loc('#mqFormat').selectOption('hex');
    await payload.fill('01 FF 0');
    assert(await loc('#mqPublish').isDisabled());
    await payload.fill('01 FF 00');
    await payload.press('Control+Enter');
    assert.equal((await messages('mqtt'))[1].format,'hex');
    await state(replay);
    assert(!await loc('#mqRetain').isChecked());
    await payload.press('Control+Enter');
    assert.equal((await messages('mqtt')).length,2);
    assert.deepEqual(await messages('transmit'), []);
});
test('分轨显示、暂停时围绕指针缩放与协议重置', async ({loc, nav, state, emit, page}) => {
    await state(online);
    await nav('scope');
    await emit(data);
    await loc('#lanes').click();
    assert.equal(await loc('#lanes').getAttribute('aria-pressed'),'true');
    await loc('#hold').click();
    await loc('#plot').hover();
    await page.mouse.wheel(0,-100);
    await page.waitForFunction(() => document.getElementById('duration').value === '5');
    assert(await loc('#realtime').isVisible());
    await loc('#realtime').click();
    assert(await loc('#realtime').isHidden());
    await state({mode:'power'});
    assert(await loc('#lanes').isDisabled());
});

test('检查更新不自动下载，安装包校验后等待用户点击运行', async ({loc, emit, messages}) => {
    const actions = async () => (await messages('update')).map(item => item.action);
    const update = (phase, progress = 0) => emit({type:'update', phase, progress, latest:'9.0.0', size:123456});
    await update('available');
    assert(await loc('#updatePanel').isHidden());
    await loc('#version').click();
    assert.deepEqual(await actions(), []);
    assert(await loc('#updateLaunch').isHidden());
    await loc('#updateDownload').click();
    assert.deepEqual(await actions(), ['download']);
    await update('downloading', 42);
    assert.equal(await loc('#updatePercent').textContent(), '42%');
    assert(await loc('#updateLaunch').isHidden());
    await update('ready', 100);
    assert.deepEqual(await actions(), ['download']);
    assert(await loc('#updateDownload').isHidden());
    await loc('#updateLaunch').click();
    await update('launched');
    assert(await loc('#updateLaunch').isHidden());
    assert(await loc('#updateFolder').isVisible());
    assert.deepEqual(await actions(), ['download','launch']);
});

async function run(browser, html, fn) {
    const context = await browser.newContext({
        offline:true, hasTouch:true, reducedMotion:'no-preference', viewport:{width:1440, height:900}
    });
    const issues = [];
    try {
        await context.route('**/*', route => { issues.push('外部请求 ' + route.request().url()); return route.abort(); });
        const page = await context.newPage();
        page.setDefaultTimeout(3000);
        page.on('pageerror', e => issues.push(e.stack || e.message));
        await page.evaluate(() => {
            window.outbox = [];
            const webview = new EventTarget();
            webview.postMessage = msg => window.outbox.push(structuredClone(msg));
            window.chrome.webview = webview;
        });
        await page.setContent(html);
        const loc = selector => page.locator(selector);
        const emit = msg => page.evaluate(data =>
            chrome.webview.dispatchEvent(new MessageEvent('message', {data})), msg);
        const messages = type => page.evaluate(t => window.outbox.filter(msg => msg.type === t), type);
        assert.equal((await messages('ready')).length, 1, issues.join('\n') || '缺少 WebView 握手');
        let current = initial;
        const state = patch => emit(current = {...current, ...patch});
        await emit({...initial, baudMin:50, baudMax:4000000,
                    baudRates:[2400,4800,9600,19200,38400,57600,115200,230400,460800,921600]});
        await emit(panel(-1, 1));
        await emit({type:'ports', ports:[]});
        const view = name => loc('#panels[data-screen="' + name + '"]').waitFor({state:'visible'});
        const nav = async name => {
            await loc('nav [data-screen="' + name + '"]').click();
            await view(name);
        };
        await fn({page, loc, nav, emit, messages, state, view});
        assert.deepEqual(issues, []);
    } catch (error) {
        if (issues.length) console.error(issues.join('\n'));
        throw error;
    } finally {
        await context.close();
    }
}

(async () => {
    const html = dashboard();
    const browser = await chromium.launch({executablePath:process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH || undefined,
        headless:true, args:['--disable-background-networking','--disable-component-update']});
    let failed = 0;
    try {
        for (const {name, run:fn} of tests) {
            try { await run(browser, html, fn); console.log('PASS', name); }
            catch (e) { ++failed; console.error('FAIL', name, e.stack || e); }
        }
    } finally { await browser.close(); }
    console.log((tests.length-failed) + '/' + tests.length + ' passed');
    if (failed) process.exitCode = 1;
})().catch(e => { console.error(e); process.exitCode = 1; });
