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

const tcpDefaults = {
    host:'127.0.0.1', port:502, listen:'127.0.0.1', serverPort:5000, noDelay:true, keepAlive:true,
    peers:[], selected:'', local:'', remote:''
};
const udpDefaults = {bind:'127.0.0.1', local:6000, peer:'127.0.0.1', port:6001};
const bleDefaults = {
    devices:[], device:'', busy:false, serviceDevice:'', services:[], maxWrite:512,
    service:'6e400001-b5a3-f393-e0a9-e50e24dcca9e', notify:'6e400003-b5a3-f393-e0a9-e50e24dcca9e',
    writable:'6e400002-b5a3-f393-e0a9-e50e24dcca9e'
};
const initial = {
    type:'state', active:false, ready:false, replay:false, recording:false, source:'serial',
    network:{tcp:tcpDefaults, udp:udpDefaults}, bluetooth:bleDefaults,
    design:'mist', split:false, sidebar:true, raw:false, direction:'', search:'', display:'文本',
    encoding:'UTF-8', caption:'串口 UART', rx:0, tx:0, rate:0, mode:'auto', project:'离线测试',
    port:'', baud:115200, bits:8, parity:'N', stop:1, flow:'无', layout:'log', timestamps:true,
    splitY:60, pins:[]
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
const communicationTools = ['mqtt','tcp','udp','ble'];
const webTools = [...communicationTools, 'serialRate'];
const nativeTools = ['2-1','2-2','4-0','5-0','5-1','5-2','5-3','5-4','5-5','6-0','7-can','7-hid'];
const toolIds = [...webTools, ...nativeTools];
const toolCard = id => '#catalog .tool-open[data-tool="' + id + '"]';
const pinButton = id => '#catalog .pin-tool[data-pin="' + id + '"]';
const shortcut = id => '#pinList button[data-tool="' + id + '"]';
const toolRequest = id => {
    const [group, tab] = id.split('-');
    return group === '7' ? {type:'page', group:7, tab:0, source:tab} :
        {type:'page', group:Number(group), tab:Number(tab)};
};
const blocked = async button => await button.isHidden() || await button.isDisabled();
const formats = '#terminal .switch:has(#asHex)';
const charts = ['scope','axis','spectrum'];
const panes = [...charts,'terminal'];
const visiblePanes = {
    split:['scope','axis','terminal'], scope:['scope','terminal'], axis:['axis','terminal'], log:['terminal'],
    charts:['scope','axis'], plot:['scope'], triad:['axis'], fft:['spectrum'], fftLog:['spectrum','terminal'],
    scopeFft:['scope','spectrum'], axisFft:['axis','spectrum'], scopeFftLog:['scope','spectrum','terminal'],
    axisFftLog:['axis','spectrum','terminal'], allCharts:charts, all:panes
};
const paneButton = (pane, action) => '#' + pane + ' .bar button[data-pane-action="' + action + '"]';
const restoreButton = pane => '#paneShelf [data-restore="' + pane + '"]';

async function checkLayout(loc, name) {
    assert.equal(await loc('#panels').getAttribute('data-screen'), 'terminal');
    assert.equal(await loc('#panels').getAttribute('data-layout'), name);
    assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), 'terminal');
    const visible = visiblePanes[name];
    for (const pane of panes) {
        const shown = visible.includes(pane);
        assert.equal(await loc('#' + pane).isVisible(), shown, name + ' / ' + pane);
        assert.equal(await loc(paneButton(pane,'zoom')).isVisible(), shown);
        assert.equal(await loc(paneButton(pane,'minimize')).isVisible(), shown && visible.length > 1);
    }
    const chartCount = visible.filter(pane => pane !== 'terminal').length;
    assert.equal(await loc('#splitX').isVisible(), chartCount >= 2);
    assert.equal(await loc('#splitX2').isVisible(), chartCount === 3);
    assert.equal(await loc('#splitY').isVisible(), chartCount > 0 && visible.includes('terminal'));
}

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

test('默认只打开收发记录，工具栏按波形、姿态、频谱顺序提供展开按钮', async ({view, loc, page, messages}) => {
    await view('terminal');
    await checkLayout(loc, 'log');
    for (const selector of ['header .project','header #theme','header #help','#terminalBar #connect',
        'body > nav','nav > hr + button[data-screen=tools]:last-child','#command','#timestamps',
        '#mode','#editProtocol',...charts.map(restoreButton)])
        assert(await loc(selector).isVisible(), selector);
    assert.deepEqual(await loc('#paneShelf [data-restore]:visible').evaluateAll(nodes =>
        nodes.map(node => node.dataset.restore)), charts);
    await page.keyboard.press('Escape');
    await checkLayout(loc, 'log');
    assert.deepEqual(await messages('options'), []);
    assert.deepEqual(await loc('nav button').evaluateAll(nodes => nodes.map(node =>
        node.dataset.screen || node.dataset.page)), ['terminal','tools']);
    assert(await loc('#pinList').isHidden());
    assert.equal(await loc('#layouts,[data-grow],#device,#chooseDevice,#deviceTypes,#studioTabs,#allTools,#mqEdit').count(), 0);
    assert.equal(await loc('header #connect,nav #help,nav [data-screen=desk],nav [data-screen=axis],nav [data-screen=scope]').count(), 0);
    const [rail,terminal] = await Promise.all(['nav','#terminal'].map(s => loc(s).boundingBox()));
    assert(rail.height > rail.width && rail.x + rail.width <= terminal.x + 1);
    assert(terminal.height > rail.height * .75);
    assert.equal(await loc('#log .line').count(), 0);
    assert(await loc('#channels').isDisabled());
    assert(await loc('#record').isDisabled());
    for (const type of ['send','transmit','record','connect']) assert.deepEqual(await messages(type), []);
});

test('侧栏滑块随页面选择上下移动，选中项保持唯一', async ({page, loc, nav}) => {
    assert(await motionEnabled(loc, 'nav'));
    for (const [name, sign] of [['tools',1],['terminal',-1]]) {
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
    const selector = formats;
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

test('收发时间开关同时作用于 RX 和 TX，隐藏时保留原始帧、时间和详情', async ({page, loc, state, emit, messages}) => {
    const button = loc('#timestamps');
    const inOut = [data.events[0], {...data.events[1], dir:'TX'}];
    await emit({...data, samples:[], events:inOut});
    assert.equal(await button.getAttribute('aria-pressed'), 'true');
    assert.deepEqual(await loc('#log .dir').allTextContents(), ['RX','TX']);
    const times = await loc('#log .stamp:visible').allTextContents();
    assert.equal(times.length, 2);
    for (const time of times) assert.match(time, /^\d{2}:\d{2}:\d{2}\.\d{3}$/);
    const frame = await loc('#frame-2').elementHandle();
    await button.click();
    assert.equal(await button.getAttribute('aria-pressed'), 'false');
    assert.equal(await loc('#log .stamp:visible').count(), 0);
    assert.deepEqual(await messages('options'), [{type:'options',timestamps:false}]);
    await state({timestamps:false});
    assert(await page.evaluate(row => row === document.getElementById('frame-2'), frame));
    assert.deepEqual(await loc('#log .stamp').allTextContents(), times);
    assert.deepEqual(await loc('#log .payload:visible').allTextContents(), ['AA','AB']);
    await emit({...data, samples:[], events:[data.events[2]]});
    assert.equal(await loc('#log .stamp:visible').count(), 0);
    assert.deepEqual(await loc('#log .dir:visible').allTextContents(), ['RX','TX','RX']);
    await loc('#frame-2').dblclick();
    const detail = await loc('#detailBody').textContent();
    assert(detail.includes(times[1]) && detail.includes('TX') && detail.includes('41 42'));
    await page.keyboard.press('Escape');
    await button.click();
    assert.deepEqual((await messages('options')).at(-1), {type:'options',timestamps:true});
    assert.equal(await loc('#log .stamp:visible').count(), 3);
    await state({timestamps:true});
    await state({timestamps:false});
    assert.equal(await loc('#log .stamp:visible').count(), 0);
    assert.equal((await messages('options')).length, 2);
    assert.deepEqual(await messages('send'), []);
});

test('手动关闭动效及系统减少动态效果，切换功能仍可用', async ({page, loc, nav}) => {
    const verify = async enabled => {
        await loc(enabled ? 'html:not(.still)' : 'html.still').waitFor();
        assert.equal(await loc('#motion').isChecked(), enabled);
        for (const selector of ['nav',formats])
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
    assert.equal(await loc(formats + ' button.on').getAttribute('id'), 'asHex');
    await page.emulateMedia({reducedMotion:'no-preference'});
    await verify(true);
});

test('终端区分空闲、等待、已连接、断开留存与回放', async ({loc, emit, state, messages}) => {
    assert.equal(await loc('#status').textContent(), '设备离线');
    assert.equal(await loc('header #project').textContent(), initial.project);
    await state({active:true, layout:'scope'});
    assert.equal(await loc('#status').textContent(), '等待连接');
    assert(await loc('#plotHint').isVisible());
    await state(online);
    assert.match(await loc('#caption').textContent(), /COM42/);
    assert.equal(await loc('#status').textContent(), '已连接');
    assert(await loc('#status.live').isVisible());
    await emit(data);
    assert(await loc('#plotHint').isHidden());
    await loc('#connect').click();
    assert.deepEqual(await messages('disconnect'), [{type:'disconnect'}]);
    await state({...initial, layout:'scope'});
    assert(await loc('#plotHint').isHidden(), '已接收的数据应在断开后保留');
    assert.equal(await loc('#log .line').count(), 3);
    await emit({type:'reset'});
    assert(await loc('#plotHint').isVisible());
    await state(replay);
    assert.equal(await loc('#status').textContent(), '只读回放');
    assert(await blocked(loc('#connect')));
    assert.deepEqual(await messages('page'), []);
    assert.deepEqual(await messages('connect'), []);
});

test('切换外观保留采样、选中帧与输入内容', async ({page, loc, nav, state, emit, messages}) => {
    await state({...online, layout:'split'});
    await nav('terminal');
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

test('终端串口按钮和 Ctrl+B 共用弹窗，准确校验并连接串口', async ({view, loc, messages, emit, state, page}) => {
    await view('terminal');
    await page.keyboard.press('Control+b');
    assert(await loc('#connection').isVisible());
    await page.keyboard.press('Escape');
    await loc('#terminalBar #connect').click();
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

async function checkPairedZoom(page, loc, first, second) {
    for (const [focus, other] of [[first,second],[second,first]]) {
        const button = loc(focus + ' button[data-pane-action="zoom"]');
        for (const restore of ['button','escape']) {
            assert(await loc(focus).isVisible() && await loc(other).isVisible());
            await button.click();
            assert.equal(await button.getAttribute('aria-pressed'), 'true');
            assert(await loc(focus).isVisible());
            assert(await loc(other).isHidden());
            if (restore === 'button') await button.click();
            else await page.keyboard.press('Escape');
            assert.equal(await button.getAttribute('aria-pressed'), 'false');
            assert(await loc(focus).isVisible() && await loc(other).isVisible());
        }
    }
}

test('联动工具与收发记录可分别放大还原，返回终端时保留原组合和草稿', async ({page, layout, loc, emit, view, state, messages}) => {
    await state(online);
    await layout('axis');
    await loc('#command').fill('AT+LINK');
    await loc('#advanced').click();
    await emit(panel(1, 2, {body:area}));
    await view('studio');
    const editor = loc('#formContent textarea');
    await editor.fill('AT+PART');
    await checkPairedZoom(page, loc, '#studio', '#terminal');
    assert.equal(await editor.inputValue(), 'AT+PART');
    assert.equal(await loc('#command').inputValue(), 'AT+LINK');
    assert(await loc('#splitStudio').isVisible());
    assert(await loc(paneButton('terminal','minimize')).isHidden());
    await loc('#back').click();
    await emit(panel(-1, 3));
    await view('terminal');
    await checkLayout(loc, 'axis');
    assert(await loc('#splitStudio').isHidden());
    assert.deepEqual((await messages('page')).map(m => m.group), [1,-1]);
    for (const type of ['send','transmit','disconnect']) assert.deepEqual(await messages(type), []);
});

test('三个图表的分析按钮直达对应设置，返回时保留终端布局与草稿', async ({layout, loc, emit, view, messages}) => {
    await loc('#command').fill('AT+PANELS');
    await layout('all');
    for (const [tab,id] of charts.entries()) {
        await loc('#' + id + 'Analysis').click();
        assert.deepEqual((await messages('page')).at(-1), {type:'page',group:3,tab});
        await emit(panel(3, 2 + tab * 2, {tab,body:{id:21,kind:'label',text:'设置 ' + id}}));
        await view('studio');
        assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), 'terminal');
        assert(await loc('#terminalBar').isHidden());
        assert((await loc('#formContent').textContent()).includes('设置 ' + id));
        await loc('#back').click();
        await emit(panel(-1, 3 + tab * 2));
        await view('terminal');
        await checkLayout(loc, 'all');
        assert.equal(await loc('#command').inputValue(), 'AT+PANELS');
    }
    assert.deepEqual((await messages('page')).map(m => m.group), [3,-1,3,-1,3,-1]);
});

test('波形分析的 A、B 线分别拖动只提交一次，空白拖动仍平移', async ({page, layout, loc, emit, view, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await layout('scope');
    await loc('#scopeAnalysis').click();
    const model = {id:19,kind:'canvas',name:'scope',end:12000,span:10000,frozen:true,
        channels:[{visible:true,label:'sin',min:0,max:3,count:3,points:[0,1,5000,3,10000,0],color:'#ffffff'}],
        comparison:[],a:{ms:4500,values:[1],frame:1},b:{ms:9500,values:[2],frame:2}};
    await emit(panel(3,2,{body:model}));
    await view('studio');
    const box = await loc('#formContent canvas').boundingBox();
    const x = f => box.x + 64 + f * (box.width - 82);
    async function move(from,to,level=.5) {
        const y = box.y + level * box.height;
        await page.mouse.move(x(from),y);
        await page.mouse.down();
        await page.mouse.move(x(to),y,{steps:6});
        await page.mouse.up();
    }
    await move(.25,.4);
    await move(.75,.7);
    const sent = await messages('form');
    assert.equal(sent.length,2);
    for (const [i,ms] of [6000,9000].entries()) {
        assert.equal(sent[i].op,'cursor');
        assert.equal(sent[i].secondary,i === 1);
        assert(Math.abs(sent[i].ms - ms) < 20);
    }
    await move(.5,.56);
    assert.equal((await messages('form')).at(-1).op,'pan');
    await emit(panel(3,2,{body:{...model,b:model.a}}));
    await move(.25,.32,.30);
    assert.equal((await messages('form')).at(-1).secondary,false);
    await move(.25,.29,.65);
    assert.equal((await messages('form')).at(-1).secondary,true);
});

test('波形分析开启联动后可调整分隔条，关闭联动自动退出放大', async ({page, layout, loc, emit, view, state, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await loc('html.still').waitFor();
    await layout('scope');
    await loc('#scopeAnalysis').click();
    await emit(panel(3, 2, {body:{id:19, kind:'label', text:'信号分析'}}));
    await view('studio');
    const zoom = loc(paneButton('studio','zoom'));
    assert(await zoom.isHidden());
    await loc('#linkLog').click();
    assert.equal((await messages('options')).at(-1)?.split, true);
    await state({split:true});
    const currentHeight = async () => (await loc('#studio').boundingBox()).height;
    const start = await currentHeight();
    await drag(page, loc('#splitStudio'), 0, -60);
    assert(await currentHeight() < start - 30);
    await loc('#splitStudio').dblclick();
    assert(Math.abs(await currentHeight() - start) < 2);
    await zoom.click();
    assert(await loc('#terminal').isHidden());
    await loc('#linkLog').click();
    assert.equal((await messages('options')).at(-1)?.split, false);
    await state({split:false});
    assert(await zoom.isHidden());
    assert(await loc('#terminal').isHidden());
    await state({split:true});
    assert(await loc('#studio').isVisible());
    assert(await loc('#terminal').isVisible());
    assert.equal(await zoom.getAttribute('aria-pressed'), 'false');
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
    assert(await blocked(loc('#connect')));
    await page.keyboard.press('Control+b');
    assert(await loc('#connection').isHidden());
    assert.deepEqual(await messages('ports'), []);
    assert.deepEqual(await messages('connect'), []);
    await emit(panel(-1, 3));
    await state({replay:false});
    assert(await loc('#transport').isHidden());
    assert(await loc('#command').isEnabled());
    assert(await loc('#send').isDisabled());
    await state(online);
    assert(await loc('#send').isEnabled());
});

test('采样、姿态、终端选帧、重置', async ({nav, emit, loc, state}) => {
    await state({...online, layout:'split'});
    await nav('terminal');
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

test('四个面板的 15 种组合均可自由切换，保留草稿和收发记录', async ({layout, loc, state, emit, messages}) => {
    await state(online);
    await emit(data);
    await loc('#command').fill('AT+KEEP');
    for (const name of Object.keys(visiblePanes)) {
        await layout(name);
        assert.equal((await messages('options')).filter(m => m.layout).at(-1)?.layout, name);
        for (const pane of panes)
            assert.equal(await loc(restoreButton(pane)).isVisible(), !visiblePanes[name].includes(pane));
        const graphs = await Promise.all(charts.filter(id => visiblePanes[name].includes(id))
            .map(id => loc('#' + id).boundingBox()));
        for (let i = 1; i < graphs.length; i++) {
            const left = graphs[i-1], right = graphs[i];
            assert(left.x + left.width <= right.x + 1 && Math.abs(left.y - right.y) < 2, name);
        }
        assert.equal(await loc('#command').inputValue(), 'AT+KEEP');
        assert.equal(await loc('#log .line').count(), 3);
        if (visiblePanes[name].includes('terminal')) {
            assert(await loc('#frame-2').isVisible());
            assert(await loc('#send').isEnabled());
            assert.equal(await loc(formats + ' button.on').getAttribute('id'), 'asText');
            if (graphs.length) {
                const terminal = await loc('#terminal').boundingBox();
                assert(graphs.every(graph => graph.y + graph.height <= terminal.y + 1), name);
                assert(Math.abs(graphs[0].x - terminal.x) < 2);
                assert(Math.abs(graphs.at(-1).x + graphs.at(-1).width - terminal.x - terminal.width) < 2);
            }
        }
    }
    for (const type of ['send','transmit','connect','disconnect','page'])
        assert.deepEqual(await messages(type), []);
});

test('各面板放大后可用原按钮或 Esc 还原到刚才的组合，最后一块不能收起', async ({page, layout, loc, state, emit}) => {
    await state(online);
    await emit(data);
    await loc('#command').fill('AT+ZOOM');
    await loc(paneButton('terminal','zoom')).click();
    await checkLayout(loc, 'all');
    for (const [before, pane, after] of [
        ['split','scope','plot'], ['charts','axis','triad'], ['scope','terminal','log'],
        ['all','spectrum','fft'], ['axisFftLog','terminal','log']
    ]) {
        await layout(before);
        const zoom = loc(paneButton(pane,'zoom'));
        await zoom.click();
        await checkLayout(loc, after);
        await zoom.click();
        await checkLayout(loc, before);
        await zoom.click();
        await checkLayout(loc, after);
        await page.keyboard.press('Escape');
        await checkLayout(loc, before);
    }
    assert.equal(await loc('#command').inputValue(), 'AT+ZOOM');
    assert.equal(await loc('#log .line').count(), 3);
    await state({layout:'triad'});
    await checkLayout(loc, 'triad');
    await page.keyboard.press('Escape');
    await checkLayout(loc, 'log');
});

const drag = async (page, target, dx, dy, xRatio = .5, yRatio = .5) => {
    const box = await target.boundingBox();
    assert(box, '找不到拖动目标 ' + target);
    const x = box.x + box.width * xRatio, y = box.y + box.height * yRatio;
    const {width,height} = page.viewportSize();
    await page.mouse.move(x,y);
    await page.mouse.down();
    await page.mouse.move(Math.min(width - 1, Math.max(1, x + dx)),
        Math.min(height - 1, Math.max(1, y + dy)), {steps:6});
    await page.mouse.up();
};
const dragDivider = (page, axis, distance) => drag(page, page.locator('#split' + axis),
    axis.startsWith('X') ? distance : 0, axis === 'Y' ? distance : 0);
const sliderValue = async slider => {
    const value = await slider.getAttribute('aria-valuenow');
    assert(value !== null && Number.isFinite(Number(value)), '无效的参考线位置 ' + value);
    return Number(value);
};

async function checkEqualCharts(loc, name) {
    const ids = visiblePanes[name].filter(id => id !== 'terminal');
    if (ids.length < 2) return;
    const widths = await Promise.all(ids.map(async id => (await loc('#' + id).boundingBox()).width));
    assert(Math.max(...widths) - Math.min(...widths) <= 1, name + ' 图表宽度不等 ' + widths.join(', '));
}

test('拖动分隔条仅保存高度，双击恢复等宽并保留收发记录', async ({page, loc, state, emit, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await loc('html.still').waitFor();
    await state({...online, layout:'split'});
    await emit(data);
    const size = () => loc('#scope').boundingBox();
    const saved = async key => (await messages('options')).filter(m => key in m).at(-1)?.[key];
    const start = await size();
    await dragDivider(page, 'X', 80);
    const wide = await size(), splitX = await sliderValue(loc('#splitX'));
    assert(wide.width > start.width + 40 && Math.abs(wide.height - start.height) < 2);
    assert(splitX > 50 && splitX <= 90);
    await dragDivider(page, 'Y', -60);
    const short = await size(), splitY = await saved('splitY');
    assert(short.height < start.height - 30 && Math.abs(short.width - wide.width) < 2);
    assert(Number.isFinite(splitY) && splitY >= 10 && splitY < 60);
    await state({splitY,rx:1250});
    assert.equal((await size()).width, wide.width);
    await loc(paneButton('scope','zoom')).click();
    await page.keyboard.press('Escape');
    assert.equal((await size()).width, wide.width);
    await loc('#splitX').dblclick();
    await checkEqualCharts(loc, 'split');
    assert.equal(await sliderValue(loc('#splitX')), 50);
    await loc('#splitY').dblclick();
    assert.equal(await saved('splitY'), 60);
    const reset = await size();
    assert(Math.abs(start.width - reset.width) < 2 && Math.abs(start.height - reset.height) < 2);
    for (const [id,key,initial] of [['splitX','ArrowLeft',50],['splitY','ArrowUp',60]]) {
        const bar = loc('#' + id);
        assert.equal(await bar.getAttribute('role'), 'separator');
        await bar.press(key);
        assert.equal(await sliderValue(bar), initial - 2);
        if (id === 'splitY') assert.equal(await saved(id), initial - 2);
        await bar.press('Home');
        assert.equal(await sliderValue(bar), initial);
    }
    assert.equal(await saved('splitX'), undefined);
    assert.equal(await loc('#log .line').count(), 3);
    assert.deepEqual(await messages('send'), []);
    assert.deepEqual(await messages('page'), []);
});

test('三图布局拖动分隔条只改变相邻两图，双击恢复原宽度', async ({page, loc, state}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await loc('html.still').waitFor();
    await state({layout:'all'});
    await checkLayout(loc, 'all');
    const widths = () => Promise.all(charts.map(async id => (await loc('#' + id).boundingBox()).width));
    const before = await widths();
    await dragDivider(page, 'X', 50);
    const first = await widths();
    assert(first[0] > before[0] + 25 && first[1] < before[1] - 25);
    assert(Math.abs(first[2] - before[2]) < 2, '左侧拖动不应改变频谱宽度');
    await dragDivider(page, 'X2', 55);
    const second = await widths();
    assert(second[1] > first[1] + 25 && second[2] < first[2] - 25);
    assert(Math.abs(second[0] - first[0]) < 2, '右侧拖动不应改变波形宽度');
    await state({rx:2000});
    const zoom = loc(paneButton('axis','zoom'));
    await zoom.click();
    await zoom.click();
    assert.deepEqual(await widths(), second);
    await loc('#splitX2').dblclick();
    const reset = await widths();
    assert(reset.every((w,i) => Math.abs(w - before[i]) < 2));
    await checkEqualCharts(loc,'all');
    for (const id of ['splitX','splitX2']) assert.equal(await sliderValue(loc('#' + id)), 50);
});

test('手动调宽后增减图表，双图和三图重新平分宽度并维持收发区高度', async ({page, loc, layout}) => {
    const logHeight = async () => (await loc('#terminal').boundingBox()).height;
    await layout('axisFftLog');
    await dragDivider(page,'Y',-45);
    const height = await logHeight();
    for (const [axis, next] of [['X','all'],['X2','scopeFftLog'],['X','all'],['X','split']]) {
        await dragDivider(page,axis,60);
        assert(await sliderValue(loc('#split' + axis)) > 50);
        await layout(next);
        await checkEqualCharts(loc,next);
        assert.equal(await logHeight(),height);
    }
});

test('只恢复终端分隔高度，忽略旧的宽度偏好，切页后不重发设置', async ({page, nav, loc, state, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await loc('html.still').waitFor();
    await state({layout:'split'});
    const before = await loc('#scope').boundingBox();
    await state({splitX:58, splitY:50});
    const after = await loc('#scope').boundingBox();
    assert(after.width === before.width && after.height < before.height);
    await checkEqualCharts(loc, 'split');
    await state({layout:'axis'});
    await checkLayout(loc, 'axis');
    await nav('udp');
    await state({rx:123});
    await nav('terminal');
    await checkLayout(loc, 'axis');
    await state({layout:'split'});
    assert.deepEqual(await loc('#scope').boundingBox(), after);
    await state({layout:'log'});
    await checkLayout(loc, 'log');
    assert.deepEqual(await messages('options'), []);
});

test('波形布局首次触控点选可见报文，保持当前布局', async ({layout, emit, loc, state}) => {
    await state(online);
    await layout('scope');
    await emit(data);
    await loc('#plot').tap();
    await loc('#frame-2.selected').waitFor({state:'visible'});
    await checkLayout(loc, 'scope');
});

test('在纯日志或带图表的日志选中采样报文，只补充展开波形', async ({layout, emit, loc, state}) => {
    await state(online);
    await emit(data);
    for (const [before, after] of [['log','scope'],['fftLog','scopeFftLog'],['axisFftLog','all']]) {
        await layout(before);
        await loc('#frame-2').click();
        await loc('#realtime').waitFor({state:'visible'});
        await checkLayout(loc, after);
        await loc('#realtime').click();
    }
});

test('双击报文打开详情，双击波形恢复实时，不意外切换布局', async ({layout, emit, state, loc, page}) => {
    await state(online);
    await emit(data);
    await layout('log');
    await loc('#frame-2').dblclick();
    await loc('#details').waitFor({state:'visible'});
    await page.waitForTimeout(380);
    await checkLayout(loc, 'log');
    await page.keyboard.press('Escape');
    await layout('scope');
    await loc('#plot').dblclick();
    await page.waitForTimeout(380);
    await checkLayout(loc, 'scope');
    assert(await loc('#realtime').isHidden());
});

test('切换协议时释放旧通道且保留终端记录', async ({nav, emit, state, loc}) => {
    await state({...online, layout:'scope'});
    await nav('terminal');
    const values = Object.fromEntries(Array.from({length:16}, (_, i) => ['CH' + i, i]));
    await emit({...data, samples:[{id:1, time:1780000000000, values}]});
    assert.equal(await loc('#channelList label').count(), 16);
    await state({mode:'power'});
    await emit({...data, events:[], samples:[{id:4, time:1780000121000, values:{voltage:3.3}}]});
    assert.match(await loc('#legend').textContent(), /voltage/);
    assert.equal(await loc('#log .line').count(), 3);
});

test('Alt 切终端布局，菜单退出与焦点、F5、Ctrl+B 和取模快捷键', async ({loc, page, view, messages, nav}) => {
    const key = value => page.keyboard.press(value);
    const focused = sel => loc(sel).evaluate(el => document.activeElement === el);
    await nav('udp');
    for (const [index, name] of ['split','scope','axis'].entries()) {
        await key('Alt+' + (index + 1));
        await view('terminal');
        await checkLayout(loc, name);
    }
    await loc('#theme').press('Enter');
    assert(await focused('#designOptions [aria-pressed=true]'));
    await key('Escape');
    assert(await focused('#theme'));
    assert(await loc('#designMenu').isHidden());
    await checkLayout(loc, 'axis');
    await key('Control+f');
    await view('terminal');
    assert(await focused('#search'));
    await key('Escape');
    await checkLayout(loc, 'log');
    await key('F5');
    assert(await loc('#connection').isVisible());
    await key('Escape');
    await key('Alt+4');
    await key('Control+b');
    assert(await loc('#connection').isVisible());
    assert.deepEqual(await messages('page'), [{type:'page',group:5,tab:2}]);
    assert.equal((await messages('ports')).length, 2);
});

test('顶部配置、工具箱回放、终端协议选择与协议编辑器只触发对应操作', async ({nav, loc, messages, state}) => {
    await loc('header .project').click();
    await nav('tools');
    await loc(toolCard('4-0')).click();
    await nav('terminal');
    await loc('#mode').selectOption('binary');
    assert.deepEqual(await messages('mode'), [{type:'mode',mode:'binary'}]);
    await state({mode:'binary'});
    assert.equal(await loc('#mode').inputValue(), 'binary');
    await loc('#editProtocol').click();
    assert.deepEqual(await messages('page'), [0,4,2].map(group => ({type:'page',group,tab:0})));
    assert.deepEqual(await messages('ports'), []);
    assert.deepEqual(await messages('connect'), []);
});

test('工具目录共 17 项，通信和速率页独立打开，CAN 与 HID 请求正确的数据源', async ({nav, loc, view, messages}) => {
    await nav('tools');
    assert.equal(await loc('#catalog [data-page="3"],#catalog [data-pin^="3-"]').count(), 0);
    assert.equal(await loc('#catalog .tool-open').count(), toolIds.length);
    assert.equal(await loc('#catalog .pin-tool').count(), toolIds.length);
    for (const id of webTools) {
        assert(await loc(pinButton(id)).isVisible());
        await loc(toolCard(id)).click();
        await view(id);
        assert(await loc('#' + id).isVisible());
        assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), 'tools');
        await nav('tools');
    }
    assert.deepEqual(await messages('page'), []);
    for (const id of nativeTools) {
        const button = loc(toolCard(id));
        const request = toolRequest(id);
        assert.equal(await button.getAttribute('data-page'), String(request.group));
        assert.equal(await button.getAttribute('data-tab'), String(request.tab));
        assert(await loc(pinButton(id)).isVisible());
        await button.click();
    }
    assert.deepEqual(await messages('page'), nativeTools.map(toolRequest));
    assert.deepEqual(await messages('options'), []);
});

test('串口速率可按 RS-485 搜索和固定，试算与终端参数互不干扰', async ({nav, loc, state, view, messages}) => {
    await nav('tools');
    for (const keyword of ['RS485', 'RS-485']) {
        await loc('#toolSearch').fill(keyword);
        assert(await loc(toolCard('serialRate')).isVisible());
    }
    await loc(pinButton('serialRate')).click();
    assert.deepEqual(await messages('options'), [{type:'options', pins:['serialRate']}]);
    await state({pins:['serialRate']});
    await loc(shortcut('serialRate')).click();
    await view('serialRate');
    assert.equal(await loc('nav button.chosen').getAttribute('data-tool'), 'serialRate');
    const settings = () => Promise.all(['Baud','Bits','Parity','Stop'].map(key => loc('#rate' + key).inputValue()));
    assert.deepEqual(await settings(), ['115200','8','N','1']);
    await loc('#rateBaud').fill('9600');
    await state({...online, baud:19200, bits:7, parity:'E', stop:2});
    assert.deepEqual(await settings(), ['9600','8','N','1']);
    await loc('#rateRead').click();
    assert.deepEqual(await settings(), ['19200','7','E','2']);
    for (const type of ['baud','connect','disconnect','send','page']) assert.deepEqual(await messages(type), []);
});

test('串口速率核对一问一答、单向传输、校验位与不可达的目标频率', async ({nav, loc}) => {
    await nav('serialRate');
    const value = async id => Number((await loc('#rate' + id).textContent()).replaceAll(',', ''));
    assert.equal(await value('Speed'), 11520);
    assert.equal(await value('Time'), 7.865);
    assert.equal(await value('Hz'), 127.15);
    const verdict = (await loc('#rateVerdict').textContent()).replaceAll(',', '');
    assert.match(verdict, /66000/);
    assert.match(verdict, /115200/);
    await loc('#rateParity').selectOption('E');
    assert.equal(await value('Time'), 8.151);
    await loc('#rateParity').selectOption('N');
    await loc('#rateWait').fill('10');
    assert.match(await loc('#rateVerdict').textContent(), /等待/);
    await loc('#rateSingle').click();
    await loc('#rateBaud').fill('9600');
    assert.equal(await value('Speed'), 960);
    assert.equal(await value('Time'), 104.167);
    await loc('#rateTx').fill('1.5');
    assert(await loc('#rateError').isVisible());
    assert(await loc('#rateResults').isHidden());
    await loc('#rateTx').fill('24');
    assert(await loc('#rateResults').isVisible());
    assert.equal(await value('Time'), 25);
    await loc('#rateBaud').fill('0');
    assert(await loc('#rateBaudError').isVisible());
    assert(await loc('#rateResults').isHidden());
});

test('串口速率自定义档位、字符格式、走线延迟和位宽换算', async ({nav, loc, view, page}) => {
    await nav('serialRate');
    const current = loc('#rateRows tr.current td');
    assert.equal(await current.nth(2).textContent(), '4,196.03');
    await loc('#rateBaud').fill('66000');
    assert.equal(await loc('#rateRows tr').count(), 3);
    assert.equal(await current.nth(4).textContent(), '100');
    assert.match(await loc('#rateVerdict').textContent(), /满足目标/);
    await loc('#rateBaud').fill('65999');
    assert.match(await loc('#rateVerdict').textContent(), /低于目标/);
    await loc('#rateTarget').fill('');
    assert(await loc('#rateVerdict').isHidden());
    await loc('#rateBits').selectOption('5');
    await loc('#rateStop').selectOption('1.5');
    await loc('#rateParity').selectOption('O');
    assert.equal(await loc('#rateUnit').textContent(), '字符/s');
    assert.match(await loc('#rateFormula').textContent(), /8\.5 位/);
    assert.equal(await loc('#rateWave span').count(), 8);
    assert.equal(await loc('#rateWave span').nth(6).textContent(), '0');
    await loc('#rateWire summary').click();
    await loc('#rateLength').fill('200');
    await loc('#rateWidth').fill('10');
    assert.match(await loc('#rateMeasured').textContent(), /单程延迟 1 µs.*100,000 bps/);
    await loc('#rateWidth').fill('0');
    assert.doesNotMatch(await loc('#rateMeasured').textContent(), /Infinity|NaN|100,000 bps/);
    await loc('#rateReset').click();
    assert.equal(await loc('#rateBaud').inputValue(), '115200');
    assert.equal(await loc('#rateWidth').inputValue(), '');
    await page.keyboard.press('Escape');
    await view('tools');
});

test('工具检索支持全角字母，回车打开唯一结果并可返回目录', async ({nav, emit, loc, view, page, messages}) => {
    await nav('tools');
    await page.keyboard.press('Control+f');
    assert(await loc('#toolSearch').evaluate(el => document.activeElement === el));
    await loc('#toolSearch').fill('WT_no_match_141');
    assert(await loc('#noTools').isVisible());
    await loc('#toolSearch').press('Escape');
    await view('tools');
    await loc('#toolSearch').fill('ＭｏｄＢｕｓ');
    assert.equal(await loc('#catalog .tool-open:visible').count(), 1);
    assert.equal(await loc('#catalog .pin-tool:visible').count(), 1);
    await loc('#toolSearch').press('Enter');
    assert.deepEqual((await messages('page')).at(-1), {type:'page', group:2, tab:2});
    await emit(panel(2, 2, {tab:2, tabs:['协议','校验','Modbus'], body:{id:14, kind:'label', text:'Modbus RTU'}}));
    await view('studio');
    assert.equal(await loc('#studioTabs button:visible').count(), 0);
    assert.match(await loc('#formContent').textContent(), /Modbus RTU/);
    await loc('#back').click();
    assert.equal((await messages('page')).at(-1)?.group, -1);
    await emit(panel(-1, 3));
    await view('tools');
    assert.equal(await loc('#bytes:visible,#calc:visible,#crc16:visible').count(), 0);
    await loc('#toolSearch').fill('');
    await loc(toolCard('2-1')).click();
    assert.deepEqual((await messages('page')).at(-1), toolRequest('2-1'));
    await emit(panel(2, 4, {tab:1, body:{id:15, kind:'label', text:'CRC 参数'}}));
    await view('studio');
    await loc('#quickCheck summary').click();
    const hex = '01 03 00 00 00 0A';
    await loc('#bytes').fill(hex);
    await loc('#bytes').press('Enter');
    assert.deepEqual(await messages('crc'), [{type:'crc',hex}]);
    await emit({type:'crc',size:6,crc16:'C5 CD',crc32:'A8 52 D7 0B',lrc:'F2'});
    assert.equal(await loc('#crc16').textContent(), 'C5 CD');
    assert.equal(await loc('#byteSize').textContent(), '6 B');
    await loc('#bytes').fill('FF');
    for (const id of ['crc16','crc32','lrc']) assert.equal(await loc('#' + id).textContent(), '—');
    await loc('#calc').click();
    assert.deepEqual((await messages('crc')).at(-1), {type:'crc',hex:'FF'});
});

test('固定和取消固定只保存选项，侧栏单击独立打开对应工具', async ({nav, loc, state, emit, view, messages}) => {
    await nav('tools');
    const pin = loc(pinButton('5-2'));
    const item = loc(shortcut('5-2'));
    assert(await loc('#pinList').isHidden());
    await pin.click();
    assert.deepEqual(await messages('options'), [{type:'options', pins:['5-2']}]);
    assert.deepEqual(await messages('page'), []);
    await state({pins:['5-2']});
    assert.equal(await pin.getAttribute('aria-pressed'), 'true');
    assert.equal(await item.count(), 1);
    await item.click();
    assert.deepEqual(await messages('page'), [toolRequest('5-2')]);
    await emit(panel(5, 2, {tab:2, body:{id:16, kind:'label', text:'字模'}}));
    await view('studio');
    assert.equal(await loc('nav button.chosen').getAttribute('data-tool'), '5-2');
    await loc('#back').click();
    await emit(panel(-1, 3));
    await view('tools');
    await pin.click();
    assert.deepEqual((await messages('options')).at(-1), {type:'options',pins:[]});
    assert.equal((await messages('page')).length, 2);
    await state({pins:[]});
    assert.equal(await item.count(), 0);
    assert.equal(await pin.getAttribute('aria-pressed'), 'false');
    assert(await loc('#pinList').isHidden());
});

test('从目录固定通信工具和回放，固定项可直接切换并保留独立的选中动画', async ({page, nav, loc, state, emit, view, messages}) => {
    await nav('tools');
    const pins = [...communicationTools, '4-0'];
    for (const [index, id] of pins.entries()) {
        await loc(pinButton(id)).click();
        const saved = pins.slice(0, index + 1);
        assert.deepEqual((await messages('options')).at(-1), {type:'options', pins:saved});
        await state({pins:saved});
        assert(await loc(shortcut(id)).isVisible());
    }
    await loc(shortcut('mqtt')).click();
    await view('mqtt');
    assert(await motionEnabled(loc, '#pinList'));
    for (const [id, sign] of [['tcp',1],['ble',1],['udp',-1]]) {
        const start = await slidePosition(loc, '#pinList', 'y');
        await loc(shortcut(id)).click();
        await view(id);
        assert.equal(await loc('nav button.chosen').getAttribute('data-tool'), id);
        await checkSlide(page, '#pinList', 'y', start, sign);
    }
    assert.deepEqual(await messages('page'), []);
    assert.deepEqual(await messages('channel'), []);
    assert.deepEqual(await messages('mqtt'), []);
    await loc(shortcut('4-0')).click();
    assert.deepEqual(await messages('page'), [toolRequest('4-0')]);
    await emit(panel(4, 2, {body:{id:18, kind:'label', text:'录制与回放'}}));
    await view('studio');
    assert.equal(await loc('nav button.chosen').getAttribute('data-tool'), '4-0');
    await loc('#back').click();
    await emit(panel(-1, 3));
    await view('udp');
    await nav('tools');
    for (const [index, id] of pins.entries()) {
        await loc(pinButton(id)).click();
        assert.deepEqual((await messages('options')).at(-1)?.pins, pins.slice(index + 1));
        assert.equal(await loc(shortcut(id)).count(), 0);
    }
    assert(await loc('#pinList').isHidden());
});

test('小窗口恢复全部固定工具，单独滚动时首尾导航保持可见', async ({page, loc, state, emit, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await page.setViewportSize({width:1000, height:660});
    await state({pins:[...toolIds, '5-2', '3-0', '3-1', '3-2', '3-3', 'unknown']});
    const list = loc('#pinList');
    const buttons = loc('#pinList button[data-tool]');
    assert.deepEqual(await buttons.evaluateAll(nodes => nodes.map(node => node.dataset.tool)), toolIds);
    assert(await list.evaluate(el => el.scrollHeight > el.clientHeight && el.clientHeight > 0));
    const positions = () => Promise.all(['terminal','tools'].map(name =>
        loc('nav [data-screen="' + name + '"]').boundingBox()));
    const before = await positions();
    assert(before[0].y >= 0 && before[1].y + before[1].height <= 660);
    await buttons.last().scrollIntoViewIfNeeded();
    const top = await list.evaluate(el => el.scrollTop);
    assert(top > 0);
    await state({pins:toolIds, rx:77});
    assert.equal(await list.evaluate(el => el.scrollTop), top);
    assert.deepEqual(await positions(), before);
    assert.deepEqual(await messages('options'), []);
    await buttons.last().click();
    assert.deepEqual(await messages('page'), [toolRequest('7-hid')]);
    await emit(panel(7, 2, {deviceSource:'hid', body:{id:17, kind:'label', text:'HID'}}));
    assert.equal(await loc('nav button.chosen').getAttribute('data-tool'), '7-hid');
    assert(await loc('#openDevice').isVisible());
    assert.equal(await loc('#deviceTypes,#studioTabs').count(), 0);
    await loc('#openDevice').click();
    assert.deepEqual(await messages('openDevice'), [{type:'openDevice',epoch:2,source:'hid'}]);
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
async function checkPaneBounds(page, name) {
    const overflow = await page.evaluate(ids => {
        const panels = document.querySelector('#panels').getBoundingClientRect();
        return ids.filter(id => {
            const pane = document.getElementById(id);
            const box = pane.getBoundingClientRect();
            if (box.width <= 0 || box.height <= 0 || box.x < panels.x - 1 || box.y < panels.y - 1 ||
                box.right > panels.right + 1 || box.bottom > panels.bottom + 1) return true;
            const bar = pane.querySelector('.bar');
            return bar.scrollWidth > bar.clientWidth + 1;
        });
    }, visiblePanes[name]);
    assert.deepEqual(overflow, [], name + ' 面板或工具栏溢出 ' + overflow.join(', '));
}

test('最小窗口将分隔条拖到边缘时限制比例，三个面板的按钮仍可操作', async ({page, loc, messages, state}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await loc('html.still').waitFor();
    await page.setViewportSize({width:1000, height:660});
    await state({layout:'split'});
    for (const [axis, distance] of [['X',-900],['X',900],['Y',-610],['Y',610]]) {
        await dragDivider(page, axis, distance);
        const key = 'split' + axis;
        const saved = (await messages('options')).filter(m => key in m).at(-1)?.[key];
        const bar = loc('#' + key), value = await sliderValue(bar);
        assert(value >= 10 && value <= 90);
        assert.equal(value, Number(await bar.getAttribute(distance < 0 ? 'aria-valuemin' : 'aria-valuemax')));
        assert.equal(saved, axis === 'Y' ? value : undefined);
        await checkPaneBounds(page, 'split');
        for (const pane of visiblePanes.split) {
            await loc(paneButton(pane,'zoom')).click({trial:true});
            await loc(paneButton(pane,'minimize')).click({trial:true});
        }
    }
});

for (const [width, height] of [[1000,660],[1280,720],[1440,900],[1920,1080]]) {
    test('视口 ' + width + ' × ' + height + ' 的导航和主要控件可操作', async ({page, nav, state, loc, emit, layout}) => {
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
        const toolbar = ['#terminalBar #connect','#mode','#editProtocol'];
        await reachable(['header .project','#theme','header #help','nav button.chosen',...toolbar]);
        await state(online);
        await emit(data);
        await reachable(['#connect','#record','#timestamps',...charts.map(restoreButton)]);
        for (const [name, controls] of [
            ['split', ['#splitX','#splitY','#hold','#axisHome','#plot','#triad','#search','#command','#send']],
            ['log', ['#format','#command','#send','#advanced','#search']],
            ['scope', ['#hold','#duration','#channels','#scopeAnalysis']],
            ['axis', ['#axisHome','#axisZero','#axisAnalysis']],
            ['charts', ['#splitX','#hold','#axisHome']],
            ['plot', ['#hold','#duration','#channels']],
            ['triad', ['#axisHome','#axisZero']],
            ['fft', ['#spectrumHold','#spectrumGuides','#spectrumAnalysis','#spectrumChannel']],
            ['fftLog', ['#splitY','#spectrumAnalysis','#timestamps']],
            ['scopeFft', ['#splitX','#scopeAnalysis','#spectrumAnalysis']],
            ['axisFft', ['#splitX','#axisAnalysis','#spectrumAnalysis']],
            ['scopeFftLog', ['#splitX','#splitY','#command']],
            ['axisFftLog', ['#splitX','#splitY','#command']],
            ['allCharts', ['#splitX','#splitX2']],
            ['all', ['#splitX','#splitX2','#splitY','#command']]
        ]) {
            await layout(name);
            const shown = visiblePanes[name];
            const panelActions = panes.flatMap(id => shown.includes(id) ?
                (shown.length > 1 ? ['zoom','minimize'] : ['zoom']).map(action => paneButton(id, action)) :
                [restoreButton(id)]);
            await reachable(['nav button.chosen','#theme',...toolbar,...controls,...panelActions]);
            await checkPaneBounds(page, name);
            await checkEqualCharts(loc, name);
        }
        await nav('tools');
        assert(await loc('#terminalBar').isHidden());
        await reachable(['nav button.chosen','#theme','#toolSearch','#catalog .tool-open','#catalog .pin-tool']);
        const columns = await loc('#catalog .tool-list').evaluateAll(groups =>
            groups.map(group => getComputedStyle(group).gridTemplateColumns.split(' ').length));
        assert.deepEqual(columns, [4,4,4,4]);
        const first = await loc('#protocolTools .tool-card').first().boundingBox();
        const fifth = await loc('#protocolTools .tool-card').nth(4).boundingBox();
        assert(fifth.y > first.y && fifth.x === first.x && fifth.width === first.width);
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
    await nav('mqtt');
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
test('分轨显示、暂停时围绕指针缩放与协议重置', async ({loc, layout, state, emit, page}) => {
    await state(online);
    await layout('scope');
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

test('波形游标跟随实时采样，拖动后冻结，读出时间差、频率和幅值差', async ({loc, layout, state, emit, page}) => {
    await state(online);
    await layout('scope');
    const toggle = loc('#scopeGuides');
    assert(await toggle.isDisabled());
    await emit(data);
    await toggle.click();
    assert.equal(await toggle.getAttribute('aria-pressed'), 'true');
    assert(await loc('#scopeMeasure').isVisible());
    assert(await loc('#legend').isHidden());
    assert(await loc('#realtime').isHidden());
    const guide = key => loc('#scopeGuidesLayer [data-guide="' + key + '"]');
    const value = key => sliderValue(guide(key));
    const readout = async id => {
        const text = await loc('#' + id).textContent();
        const number = Number.parseFloat(text);
        assert(Number.isFinite(number), id + ' 未显示数值 ' + text);
        return number;
    };
    const checkTime = async () => {
        const seconds = Math.abs(await value('B') - await value('A')) / 1000;
        assert(seconds > 1);
        assert.match(await loc('#guideDeltaTime').textContent(), /\bs\b/);
        assert.match(await loc('#guideFrequency').textContent(), /Hz/);
        assert(Math.abs(await readout('guideDeltaTime') - seconds) < .01);
        assert(Math.abs(await readout('guideFrequency') * seconds - 1) < .01);
        return seconds;
    };
    const first = await checkTime();
    const startA = await value('A'), startB = await value('B');
    const last = data.samples.at(-1);
    await emit({...data, events:[], samples:[{...last,id:4,time:last.time + 500}]});
    assert(await loc('#realtime').isHidden());
    assert.equal(await value('A'), startA);
    assert.equal(await value('B'), startB);
    await drag(page, guide('A'), 65, 0);
    await loc('#realtime').waitFor({state:'visible'});
    assert(await value('A') > startA);
    assert.equal(await value('B'), startB);
    await drag(page, guide('B'), -55, 0);
    assert(await value('B') < startB);
    assert(await checkTime() < first);
    await loc('#guideChannel').selectOption('pitch');
    assert.equal(await loc('#guideChannel').inputValue(), 'pitch');
    await loc('#guideChannel').selectOption('roll');
    for (const key of ['Y1','Y2']) {
        const from = await value(key);
        await drag(page, guide(key), 0, -16);
        assert(await value(key) > from, key + ' 向上拖动时应增大');
        const delta = Math.abs(await value('Y2') - await value('Y1'));
        assert(Math.abs(Math.abs(await readout('guideDeltaY')) - delta) < .01);
    }
    await guide('A').press('Home');
    await guide('B').press('Home');
    assert.equal(await value('A'), await value('B'));
    assert.equal(await readout('guideDeltaTime'), 0);
    assert.equal(await loc('#guideFrequency').textContent(), '—');
    await guide('B').press('ArrowRight');
    assert.equal(await value('B') - await value('A'), 1);
    assert.equal(await readout('guideFrequency'), 1000);
    await loc('#guideReset').click();
    assert.equal(await value('A'), startA);
    assert.equal(await value('B'), startB);
    await loc('#realtime').click();
    assert(await loc('#realtime').isHidden());
    assert(await loc('#scopeMeasure').isVisible());
    await toggle.click();
    assert(await loc('#scopeMeasure').isHidden());
    assert(await loc('#legend').isVisible());
    await toggle.click();
    await emit({type:'reset'});
    assert(await loc('#scopeGuidesLayer').isHidden());
    assert.equal(await toggle.getAttribute('aria-pressed'), 'false');
});

const spectrumData = {
    bins:Array.from({length:129}, (_,i) => i === 32 ? 2.5 : 0),
    rate:256, channels:['A','B'], channel:'A', title:'A', hint:'', paused:false
};

test('展开频谱后显示峰值、通道与暂停状态，常规状态刷新保留频谱', async ({state, layout, messages, loc, emit, nav}) => {
    await state(online);
    await layout('fftLog');
    const select = loc('#spectrumChannel'), hold = loc('#spectrumHold');
    assert(await loc('#spectrumHint').isVisible());
    assert(await hold.isDisabled());
    assert(await loc('#spectrumGuides').isDisabled());
    await state({layout:'fftLog', spectrum:spectrumData});
    assert(await loc('#spectrumHint').isHidden());
    assert.equal(await loc('#spectrumPeak').textContent(), '32 Hz');
    assert.equal(await loc('#spectrumAmplitude').textContent(), '2.5');
    assert.equal(await loc('#spectrumResolution').textContent(), '1 Hz');
    assert.equal(await select.inputValue(), 'A');
    await select.selectOption('B');
    assert.equal((await messages('options')).at(-1)?.spectrumChannel, 'B');
    const next = {...spectrumData, channel:'B', title:'B', rate:512};
    await state({spectrum:next});
    assert.equal(await loc('#spectrumPeak').textContent(), '64 Hz');
    await hold.click();
    assert.equal((await messages('options')).at(-1)?.spectrumPaused, true);
    await state({spectrum:{...next, paused:true}});
    assert.equal(await hold.getAttribute('aria-pressed'), 'true');
    assert(await select.isDisabled());
    await state({rx:2088});
    assert.equal(await loc('#spectrumPeak').textContent(), '64 Hz');
    assert.equal(await select.inputValue(), 'B');
    await hold.click();
    assert.equal((await messages('options')).at(-1)?.spectrumPaused, false);
    await state({spectrum:next});
    assert.equal(await hold.getAttribute('aria-pressed'), 'false');
    assert(await select.isEnabled());
    const visibility = async () => (await messages('options')).filter(m => 'spectrumVisible' in m)
        .map(m => m.spectrumVisible);
    await nav('tools');
    assert.equal((await visibility()).at(-1), false);
    await nav('terminal');
    await checkLayout(loc, 'fftLog');
    assert.deepEqual((await visibility()).slice(-2), [false,true]);
    assert.equal(await loc('#spectrumPeak').textContent(), '64 Hz');
    await emit({type:'reset'});
    assert(await loc('#spectrumHint').isVisible());
    assert.equal(await loc('#spectrumPeak').textContent(), '—');
    assert(await hold.isDisabled());
    assert.deepEqual(await messages('send'), []);
});

test('频谱探针和两条参考线可独立移动，键盘逐频点调整至直流和采样率一半', async ({page, loc, state, messages}) => {
    await state({layout:'fft', spectrum:spectrumData});
    await checkLayout(loc, 'fft');
    await loc('#spectrumPlot').hover();
    await loc('#spectrumProbe').waitFor({state:'visible'});
    assert.match(await loc('#spectrumProbe').textContent(), /Hz/);
    const guides = loc('#spectrumGuides');
    assert.equal(await guides.getAttribute('aria-pressed'), 'false');
    await guides.click();
    assert.equal(await guides.getAttribute('aria-pressed'), 'true');
    const a = loc('#spectrumA'), b = loc('#spectrumB');
    const delta = loc('#spectrumDelta');
    assert.equal(await sliderValue(a), 32);
    assert.equal(await sliderValue(b), 96);
    assert.equal(await delta.textContent(), 'Δ 64 Hz');
    await drag(page, a, 75, 0);
    const moved = await sliderValue(a);
    assert(moved > 32);
    assert.equal(await sliderValue(b), 96);
    await drag(page, b, -65, 0);
    assert.equal(await sliderValue(a), moved);
    const right = await sliderValue(b);
    assert(right < 96 && right > moved);
    assert.equal(await delta.textContent(), 'Δ ' + (right - moved) + ' Hz');
    await a.press('ArrowRight');
    assert.equal(await sliderValue(a), moved + 1);
    await a.press('Home');
    await b.press('End');
    assert.equal(await sliderValue(a), 0);
    assert.equal(await sliderValue(b), 128);
    assert.equal(await delta.textContent(), 'Δ 128 Hz');
    await guides.click();
    assert(await a.isHidden() && await b.isHidden() && await delta.isHidden());
    assert.equal((await messages('options')).filter(m => 'spectrumPaused' in m).length, 0);
});

test('三轴参考角可单独拖动、键盘微调和归零，实测值不被改写', async ({page, loc, state, emit, layout}) => {
    await state(online);
    await layout('axis');
    await emit(data);
    const toggle = loc('#axisGuides');
    assert.equal(await toggle.getAttribute('aria-pressed'), 'false');
    await toggle.click();
    assert.equal(await toggle.getAttribute('aria-pressed'), 'true');
    const axes = ['roll','pitch','yaw'];
    const controls = loc('.axis-scene .angle-guides');
    const dial = id => controls.locator('[data-angle="' + id + '"]');
    const slider = id => dial(id).locator('[role=slider]');
    const readings = () => Promise.all(axes.map(id => loc('#' + id).textContent()));
    const targets = () => Promise.all(axes.map(id => sliderValue(slider(id))));
    const measured = await readings();
    assert.deepEqual(await targets(), [0,0,0]);
    for (const id of axes) {
        const knob = slider(id);
        const {width,height} = await knob.boundingBox();
        await drag(page, knob, .4 * width, .4 * height, .5, .1);
        const value = await sliderValue(knob);
        assert(Math.abs(value - 90) < 4, id + ' 从正上方拖到右侧应接近 +90°');
        for (const other of axes.filter(axis => axis !== id)) assert.equal(await sliderValue(slider(other)), 0);
        await knob.press('ArrowLeft');
        assert(Math.abs(await sliderValue(knob) - value + 1) < .01);
        await knob.press('ArrowRight');
        assert.equal(await sliderValue(knob), value);
        await knob.press('Home');
        assert.equal(await sliderValue(knob), 0);
    }
    const field = dial('roll').locator('input[type=number]');
    await field.fill('15.5');
    await field.press('Enter');
    assert.deepEqual(await targets(), [15.5,0,0]);
    assert.match(await dial('roll').locator('.angle-delta').textContent(), /[-−]12\.5°/);
    await toggle.click();
    assert(await controls.isHidden());
    await toggle.click();
    assert.deepEqual(await targets(), [15.5,0,0]);
    assert.deepEqual(await readings(), measured);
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

// 独立通信页使用真实前端控件，连接状态和原始收发批次均由消息替身注入。
function channelState(source, patch = {}) {
    const state = {source, active:true, ready:true, replay:false};
    if (source === 'ble') state.bluetooth = {...bleDefaults, ...patch};
    else {
        const mode = source === 'server' ? 'tcp' : source;
        state.network = {...initial.network, [mode]:{...initial.network[mode], ...patch}};
    }
    return state;
}
const channelPacket = (source, peer, data, dir = 'RX') => ({
    source, peer, dir, time:1780000000000, size:Buffer.byteLength(data), payload:Buffer.from(data).toString('base64')
});

test('四个通信工具的设置区与收发区分别放大和还原，不重连或发送', async ({page, nav, loc, state, messages}) => {
    await page.emulateMedia({reducedMotion:'reduce'});
    await state({mqtt:mqttDefaults});
    for (const screen of communicationTools) {
        await nav(screen);
        const root = '#' + screen;
        const editor = loc(screen === 'mqtt' ? '#mqPayload' : root + ' .ch-payload');
        await editor.fill('draft-' + screen);
        const divider = loc('#split-' + screen);
        const width = async () => (await loc(root + ' .mq-sidebar').boundingBox()).width;
        const initial = await width();
        await divider.press('ArrowRight');
        assert(await width() > initial);
        await divider.dblclick();
        assert(Math.abs(await width() - initial) < 1);
        await checkPairedZoom(page, loc, root + ' .mq-sidebar', root + ' .mq-main');
        assert.equal(await editor.inputValue(), 'draft-' + screen);
        assert.equal(await loc('#panels').getAttribute('data-screen'), screen);
    }
    for (const type of ['channel','mqtt','page','connect','disconnect','send']) assert.deepEqual(await messages(type), []);
});

test('小窗口独立通信页只显示本页的连接按钮，F5 不触发串口设置', async ({page, nav, loc, state, messages}) => {
    await page.setViewportSize({width:1000, height:660});
    await state({mqtt:mqttDefaults});
    for (const screen of ['mqtt','tcp','udp','ble']) {
        await nav(screen);
        assert.equal(await loc('#terminalBar:visible,#connect:visible,#mode:visible,#mqEdit').count(), 0);
        assert.equal(await loc('#mqConnect:visible,.ch-connect:visible').count(), 1);
        const button = loc(screen === 'mqtt' ? '#mqConnect' : '#' + screen + ' .ch-connect');
        if (screen === 'ble') {
            assert(await button.isDisabled(), '未选择设备前不能发起蓝牙连接');
            await state({bluetooth:{...bleDefaults, devices:[{id:'board-a',name:'Board'}]}});
            await loc('#bleDevice').selectOption('board-a');
        }
        await button.click({trial:true});
    }
    await nav('mqtt');
    await page.keyboard.press('F5');
    assert(await loc('#mqSetup').isVisible());
    await page.keyboard.press('Escape');
    await nav('tcp');
    await page.keyboard.press('F5');
    await state(channelState('tcp'));
    await nav('terminal');
    assert(await blocked(loc('#connect')));
    await page.keyboard.press('F5');
    await page.keyboard.press('Control+b');
    assert(await loc('#connection').isHidden());
    assert.deepEqual(await messages('ports'), []);
    assert.deepEqual(await messages('disconnect'), []);
    assert.equal((await messages('channel')).length, 1);
    await nav('tcp');
    await page.keyboard.press('F5');
    assert.deepEqual((await messages('channel')).map(m => [m.source,m.action]),
        [['tcp','connect'],['tcp','disconnect']]);
});

test('离开 MQTT 后终端重新配置串口，不会重开之前的 MQTT 表单', async ({nav, loc, state, messages}) => {
    await state({source:'mqtt',mqtt:mqttDefaults});
    await nav('mqtt');
    await nav('terminal');
    await loc('#connect').click();
    assert(await loc('#connection').isVisible());
    assert(await loc('#mqSetup').isHidden());
    assert.deepEqual(await messages('ports'),[{type:'ports'}]);
    assert.deepEqual(await messages('mqtt'),[]);
});

test('终端姿态沿用工具中的传感器映射和单位，常规刷新不会重置积分', async ({loc, state, emit}) => {
    const orientation = {mapping:['a','b','c','u','v','w'],radians:true,mps:true,blend:.04};
    await state({...online,orientation});
    const frame = (id,time) => emit({...data,events:[],samples:[{id,time,values:{a:0,b:4.903325,c:8.492808,u:0,v:0,w:Math.PI}}]});
    await frame(1,5000);
    assert.match(await loc('#roll').textContent(),/30\.00/);
    await state({rx:1072,orientation:{...orientation}});
    await frame(2,5100);
    assert.match(await loc('#yaw').textContent(),/18\.00/);
    await state({orientation:{...orientation,mapping:[]}});
    assert.equal(await loc('#yaw').textContent(), '—');
});

test('从工具箱打开 TCP、UDP 和蓝牙，保留独立草稿与本页搜索', async ({page, nav, loc, messages}) => {
    await page.setViewportSize({width:1000, height:660});
    const screens = ['tcp','udp','ble'];
    for (const screen of screens) {
        await nav(screen);
        assert.equal(await loc('nav button.chosen').getAttribute('data-screen'), 'tools');
        assert.equal(await loc('.channel:visible').count(), 1);
        assert(await loc('#mqtt').isHidden());
        const draft = loc('#' + screen + ' .ch-payload');
        assert.equal(await draft.inputValue(), '');
        await draft.fill('draft-' + screen);
        assert(await loc('#' + screen + ' .ch-send').isDisabled());
        await page.keyboard.press('Control+f');
        assert(await loc('#' + screen + ' .ch-search').evaluate(el => el === document.activeElement));
    }
    for (const screen of screens) {
        await nav(screen);
        assert.equal(await loc('#' + screen + ' .ch-payload').inputValue(), 'draft-' + screen);
    }
    assert.deepEqual(await messages('channel'), []);
    assert.deepEqual(await messages('send'), []);
});

test('TCP 客户端的地址、选项、HEX 校验与发送行尾', async ({nav, loc, state, messages}) => {
    await nav('tcp');
    const host = 'localhost', port = 1502;
    await loc('#tcpHost').fill(host);
    await loc('#tcpPort').fill(String(port));
    await loc('#tcpNoDelay').uncheck();
    await loc('#tcpKeepAlive').check();
    await loc('#tcp .ch-connect').click();
    const [connect] = await messages('channel');
    assert.equal(connect.action, 'connect');
    assert.equal(connect.source, 'tcp');
    assert.equal(connect.config.host, host);
    assert.equal(connect.config.port, port);
    assert.equal(connect.config.noDelay, false);
    assert.equal(connect.config.keepAlive, true);
    const connected = channelState('tcp', {host, port, noDelay:false,
        local:'127.0.0.1:42000', remote:'127.0.0.1:1502'});
    await state({...connected, ready:false});
    const payload = loc('#tcp .ch-payload');
    await loc('#tcp .ch-format').selectOption('hex');
    await loc('#tcp .ch-ending').selectOption({index:3});
    await payload.fill('FF 00 01');
    assert(await loc('#tcp .ch-send').isDisabled());
    await state(connected);
    assert(await loc('#tcpHost').isDisabled());
    await payload.fill('FF 00 0');
    assert(await loc('#tcp .ch-send').isDisabled());
    await payload.fill('FF 00 01');
    await payload.press('Control+Enter');
    const out = await messages('channel');
    assert.equal(out.length, 2);
    assert.equal(out[1].source, 'tcp');
    assert.equal(out[1].action, 'send');
    assert.equal(out[1].format, 'hex');
    assert.equal(out[1].payload, 'FF 00 01');
    assert.equal(out[1].ending, 3);
    assert.deepEqual(await messages('send'), []);
    await loc('#tcp .ch-connect').click();
    assert.equal((await messages('channel')).at(-1).action, 'disconnect');
});

test('TCP 服务端监听、切换客户端和定向发送', async ({nav, loc, state, messages}) => {
    await nav('tcp');
    await loc('#tcpMode button[data-role=server]').click();
    const listen = '127.0.0.1', serverPort = 5012;
    await loc('#tcpListen').fill(listen);
    await loc('#tcpServerPort').fill(String(serverPort));
    await loc('#tcp .ch-connect').click();
    const [request] = await messages('channel');
    assert.equal(request.action, 'connect');
    assert.equal(request.source, 'server');
    assert.equal(request.config.listen, listen);
    assert.equal(request.config.serverPort, serverPort);
    const server = {listen, serverPort, local:listen + ':' + serverPort};
    await state({...channelState('server', server), ready:false});
    await loc('#tcp .ch-payload').fill('ping');
    assert(await loc('#tcp .ch-send').isDisabled());
    const peers = [{id:'11', address:listen, port:41001}, {id:'12', address:listen, port:41002}];
    await state(channelState('server', {...server, peers, selected:'11', remote:listen + ':41001'}));
    assert.equal(await loc('#tcpClients .ch-peer').count(), 2);
    await loc('#tcpClients .ch-peer').filter({hasText:'41002'}).locator('button').first().click();
    const second = (await messages('channel')).at(-1);
    assert.equal(second.action, 'target');
    assert.equal(second.id, '12');
    await state(channelState('server', {...server, peers, selected:'12', remote:listen + ':41002'}));
    await loc('#tcp .ch-send').click();
    const sent = (await messages('channel')).at(-1);
    assert.equal(sent.action, 'send');
    assert.equal(sent.source, 'server');
    assert.equal(sent.id, '12');
    assert.equal(sent.payload, 'ping');
    await state({...channelState('server', {...server, peers:[peers[0]]}), ready:false});
    assert(await loc('#tcp .ch-send').isDisabled());
});

test('UDP 绑定、编辑目标时禁止发送、应用目标和回复最近来源', async ({nav, loc, state, emit, messages}) => {
    await nav('udp');
    const config = {bind:'127.0.0.1', local:6110, peer:'127.0.0.1', port:6111};
    await loc('#udpBind').fill(config.bind);
    await loc('#udpLocal').fill(String(config.local));
    await loc('#udpPeer').fill(config.peer);
    await loc('#udpPort').fill(String(config.port));
    await loc('#udp .ch-connect').click();
    const [open] = await messages('channel');
    assert.equal(open.action, 'connect');
    assert.equal(open.source, 'udp');
    assert.deepEqual(open.config, config);
    await state(channelState('udp', config));
    await loc('#udp .ch-payload').fill('hello');
    assert(await loc('#udp .ch-send').isEnabled());
    await loc('#udpPort').fill('6112');
    assert(await loc('#udp .ch-send').isDisabled());
    await loc('#udp .ch-payload').press('Control+Enter');
    assert.equal((await messages('channel')).length, 1);
    await loc('#udpApply').click();
    const apply = (await messages('channel')).at(-1);
    assert.equal(apply.action, 'target');
    assert.equal(apply.port, 6112);
    assert.equal(apply.peer, config.peer);
    assert(await loc('#udp .ch-send').isDisabled());
    await state(channelState('udp', {...config, port:6112}));
    await loc('#udp .ch-send').click();
    const sent = (await messages('channel')).at(-1);
    assert.equal(sent.action, 'send');
    assert.equal(sent.source, 'udp');
    assert.equal(sent.port, 6112);
    assert.equal(sent.peer, config.peer);
    await emit({type:'channelData', skipped:0, items:[channelPacket('udp', '127.0.0.2:6113', 'reply')]});
    await loc('#udpSources .ch-peer button').first().click();
    const target = (await messages('channel')).at(-1);
    assert.equal(target.action, 'target');
    assert.equal(target.peer, '127.0.0.2');
    assert.equal(target.port, 6113);
});

test('独立页按收发方向、内容和对端筛选，安全显示文本及二进制', async ({nav, loc, state, emit}) => {
    await state(channelState('udp'));
    await nav('udp');
    await emit({type:'channelData', skipped:0, items:[
        channelPacket('udp','127.0.0.1:6001','relay on','TX'),
        channelPacket('udp','127.0.0.1:6010','<img src=x>温度'),
        channelPacket('udp','127.0.0.1:6011',Buffer.from([0,255,17]))
    ]});
    const events = loc('#udp .ch-entries .ch-event');
    assert.equal(await events.count(), 3);
    assert.equal(await loc('#udp .ch-entries img').count(), 0);
    await loc('#udp .ch-direction').selectOption('RX');
    assert.equal(await events.count(), 2);
    await loc('#udp .ch-search').fill('温度');
    assert.equal(await events.count(), 1);
    assert.match(await events.first().textContent(), /<img src=x>温度/);
    await loc('#udp .ch-search').fill('6011');
    await loc('#udp .ch-display').selectOption('hex');
    assert.equal(await events.count(), 1);
    assert.match(await events.first().textContent(), /00 FF 11/i);
    await nav('tcp');
    assert.equal(await loc('#tcp .ch-entries .ch-event').count(), 0);
    await nav('udp');
    await loc('#udp .ch-clear').click();
    assert.equal(await events.count(), 0);
});

test('蓝牙配对设备刷新、发现服务、UUID 配置及写入长度', async ({nav, loc, state, messages}) => {
    await nav('ble');
    assert(await loc('#ble .ch-connect').isDisabled());
    await loc('#bleRefresh').click();
    const [refresh] = await messages('channel');
    assert.equal(refresh.source, 'ble');
    assert.equal(refresh.action, 'refresh');
    await state({bluetooth:{...bleDefaults, busy:true}});
    for (const selector of ['#bleRefresh', '#bleDiscover', '#ble .ch-connect'])
        assert(await loc(selector).isDisabled(), selector);
    const device = 'paired-a', devices = [{id:device, name:'BLE Test'}];
    await state({bluetooth:{...bleDefaults, devices}});
    await loc('#bleDevice').selectOption(device);
    await loc('#bleDiscover').click();
    const discovery = (await messages('channel')).at(-1);
    assert.equal(discovery.action, 'discover');
    assert.equal(discovery.id, device);
    const {service, notify, writable} = bleDefaults;
    const ble = {...bleDefaults, devices, device, serviceDevice:device, services:[{uuid:service, characteristics:[
        {uuid:notify, notify:true, write:false, read:false}, {uuid:writable, notify:false, write:true, read:false}
    ]}]};
    await state({bluetooth:ble});
    for (const [name, value] of [['Service',service], ['Notify',notify], ['Writable',writable]])
        assert.equal((await loc('#ble' + name).inputValue()).toLowerCase(), value);
    await loc('#ble .ch-connect').click();
    const connection = (await messages('channel')).at(-1);
    assert.equal(connection.action, 'connect');
    assert.equal(connection.source, 'ble');
    assert.equal(connection.config.device, device);
    assert.equal(connection.config.notify.toLowerCase(), notify);
    assert.equal(connection.config.writable.toLowerCase(), writable);
    assert.equal(connection.config.service.toLowerCase(), service);
    await state(channelState('ble', ble));
    const draft = loc('#ble .ch-payload');
    await draft.fill('A'.repeat(513));
    assert(await loc('#ble .ch-send').isDisabled());
    await draft.fill('AT');
    await loc('#ble .ch-encoding').selectOption('ASCII');
    await loc('#ble .ch-send').click();
    const write = (await messages('channel')).at(-1);
    assert.equal(write.action, 'send');
    assert.equal(write.source, 'ble');
    assert.equal(write.encoding, 'ASCII');
    assert.equal(write.payload, 'AT');
});

test('蓝牙单次读取只列出当前设备的可读特征，切换设备后不沿用', async ({nav, loc, state, messages, emit}) => {
    await nav('ble');
    const device = 'sensor-a', devices = [{id:device,name:'Sensor'},{id:'sensor-b',name:'Other'}];
    const service = '0000180f-0000-1000-8000-00805f9b34fb';
    const characteristic = '00002a19-0000-1000-8000-00805f9b34fb';
    const ble = {...bleDefaults, devices, device, serviceDevice:device, services:[{uuid:service,characteristics:[
        {uuid:characteristic,read:true}, {uuid:bleDefaults.writable,write:true,read:false}
    ]}]};
    await state({bluetooth:ble});
    assert(await loc('#bleRead').isVisible());
    assert.equal(await loc('#bleReadable option').count(),1);
    assert.match(await loc('#bleReadable option').textContent(),/电池电量/);
    await loc('#bleRead').click();
    const req = (await messages('channel')).at(-1);
    assert.equal(req.action,'read');
    assert.equal(req.id,device);
    assert.equal(req.service,service);
    assert.equal(req.characteristic,characteristic);
    await state({bluetooth:{...ble,busy:true}});
    assert(await loc('#bleRead').isDisabled());
    await state({bluetooth:ble});
    await emit({type:'channelData', skipped:0, items:[channelPacket('ble','读取 · Sensor', Buffer.from([93]))]});
    await loc('#ble .ch-display').selectOption('dec');
    assert.equal(await loc('#ble .ch-event pre').textContent(), '93');
    await loc('#bleDevice').selectOption('sensor-b');
    assert(await loc('#bleRead').isHidden());
    assert.equal(await loc('#bleReadable option').count(),0);
});

test('独立通信页在其他数据源在线或只读回放时禁止连接和发送', async ({nav, loc, state, messages}) => {
    for (const mode of [online, replay]) {
        await state(mode);
        for (const screen of ['tcp','udp','ble']) {
            await nav(screen);
            const prefix = '#' + screen + ' ';
            const draft = loc(prefix + '.ch-payload');
            if (await draft.isEditable()) {
                await draft.fill('ping');
                await draft.press('Control+Enter');
            }
            assert(await loc(prefix + '.ch-connect').isDisabled());
            assert(await loc(prefix + '.ch-send').isDisabled());
        }
    }
    assert.deepEqual(await messages('channel'), []);
    assert.deepEqual(await messages('send'), []);
    assert.deepEqual(await messages('disconnect'), []);
});

test('TCP 定时发送遵循次数限制，断开后不继续发送', async ({nav, loc, state, page, messages}) => {
    const ready = channelState('tcp', {local:'127.0.0.1:42000', remote:'127.0.0.1:502'});
    await state(ready);
    await nav('tcp');
    await loc('#tcp .ch-payload').fill('poll');
    await loc('#tcp .ch-repeat').click();
    assert(await loc('#tcp .ch-timing').isVisible());
    await loc('#tcp .ch-interval').fill('250');
    await loc('#tcp .ch-times').fill('2');
    await loc('#tcp .ch-start').click();
    await page.waitForFunction(() => window.outbox.filter(m => m.type === 'channel' && m.action === 'send').length >= 2);
    const sends = async () => (await messages('channel')).filter(m => m.action === 'send');
    await page.waitForTimeout(350);
    assert.equal((await sends()).length, 2);
    assert((await sends()).every(m => m.source === 'tcp' && m.payload === 'poll'));
    await loc('#tcp .ch-start').click();
    await state({...ready, active:false, ready:false});
    await page.waitForTimeout(350);
    assert.equal((await sends()).length, 3);
});

test('UDP 定时发送在切页时立即停止，返回时保留草稿且不自动重启', async ({nav, loc, state, page, messages, view}) => {
    await state(channelState('udp'));
    await nav('udp');
    const draft = loc('#udp .ch-payload');
    await draft.fill('probe');
    await loc('#udp .ch-repeat').click();
    await loc('#udp .ch-interval').fill('250');
    await loc('#udp .ch-times').fill('5');
    // 在同一轮事件循环内启动并切页，区分立即停止和下一次计时回调才停止。
    const locked = await page.evaluate(() => {
        const input = document.querySelector('#udp .ch-payload');
        document.querySelector('#udp .ch-start').click();
        const during = input.readOnly;
        document.querySelector('nav [data-screen=terminal]').click();
        return [during, input.readOnly];
    });
    assert.deepEqual(locked, [true, false]);
    await view('terminal');
    assert.equal(await loc('#udp .ch-running').textContent(), '已停止');
    await nav('udp');
    assert.equal(await draft.inputValue(), 'probe');
    assert(await draft.isEditable());
    assert(await loc('#udp .ch-send').isEnabled());
    await page.waitForTimeout(550);
    const sent = await messages('channel');
    assert.equal(sent.length, 1);
    assert.equal(sent[0].action, 'send');
    assert.equal(sent[0].source, 'udp');
    assert.equal(sent[0].payload, 'probe');
});

test('TCP 暂停预览仍收包，恢复后载入原始 HEX 不发送且保留草稿', async ({nav, loc, state, emit, messages}) => {
    const peer = '127.0.0.1:502';
    await state(channelState('tcp', {local:'127.0.0.1:42000', remote:peer}));
    await nav('tcp');
    const events = loc('#tcp .ch-entries .ch-event');
    const draft = loc('#tcp .ch-payload');
    const freeze = loc('#tcp .ch-freeze');
    await draft.fill('pending');
    await loc('#tcp .ch-ending').selectOption({index:3});
    await emit({type:'channelData', skipped:0, items:[channelPacket('tcp', peer, 'READY')]});
    await freeze.click();
    assert.equal(await freeze.getAttribute('aria-pressed'), 'true');
    const bytes = Buffer.from([0,255,65,13,10]);
    await emit({type:'channelData', skipped:0, items:[
        channelPacket('tcp', peer, bytes), {...channelPacket('tcp', peer, 'partial'), size:2500}
    ]});
    assert.equal(await events.count(), 1);
    assert.equal(await events.first().locator('pre').textContent(), 'READY');
    assert.match(await loc('#tcp .ch-notice').textContent(), /新增 2 条/);
    assert.equal(await loc('#tcp .ch-stats small').first().textContent(), '3 条');
    await freeze.click();
    assert.equal(await freeze.getAttribute('aria-pressed'), 'false');
    assert.equal(await events.count(), 3);
    assert.equal(await draft.inputValue(), 'pending');
    assert(await events.last().getByRole('button', {name:'载入'}).isDisabled());
    await events.nth(1).getByRole('button', {name:'载入'}).click();
    assert.equal(await loc('#tcp .ch-format').inputValue(), 'hex');
    assert.equal(await loc('#tcp .ch-ending').evaluate(el => el.selectedIndex), 0);
    assert.equal(await draft.inputValue(), '00 FF 41 0D 0A');
    await loc('#tcp .ch-clear').click();
    assert.equal(await events.count(), 0);
    await nav('udp');
    await nav('tcp');
    assert.equal(await draft.inputValue(), '00 FF 41 0D 0A');
    assert.equal(await loc('#tcp .ch-format').inputValue(), 'hex');
    assert.deepEqual(await messages('channel'), []);
    assert.deepEqual(await messages('send'), []);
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
        // 原生端只在频谱变化时附带该字段，普通状态刷新不应清空上次结果。
        const state = patch => {
            const {spectrum, ...rest} = patch;
            current = {...current, ...rest};
            return emit(spectrum === undefined ? current : {...current, spectrum});
        };
        await emit({...initial, baudMin:50, baudMax:4000000,
                    baudRates:[2400,4800,9600,19200,38400,57600,115200,230400,460800,921600]});
        await emit(panel(-1, 1));
        await emit({type:'ports', ports:[]});
        const view = name => loc('#panels[data-screen="' + name + '"]').waitFor({state:'visible'});
        const nav = async name => {
            const fromCatalog = webTools.includes(name);
            const target = fromCatalog ? 'tools' : name;
            await loc('nav > button[data-screen="' + target + '"]').click();
            if (fromCatalog) {
                await view('tools');
                await loc(toolCard(name)).click();
            }
            await view(name);
        };
        const layout = async name => {
            // 先恢复要显示的面板，再收起其他面板，避免请求空布局。
            const desired = visiblePanes[name];
            for (const pane of desired) {
                if (await loc('#' + pane).isHidden()) await loc(restoreButton(pane)).click();
            }
            for (const pane of panes) {
                if (!desired.includes(pane) && await loc('#' + pane).isVisible())
                    await loc(paneButton(pane,'minimize')).click();
            }
            await checkLayout(loc, name);
        };
        await fn({page, loc, nav, emit, messages, state, view, layout});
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
