(() => {
    'use strict';
    const sourceNames={serial:'串口',mqtt:'MQTT',ble:'蓝牙 BLE',tcp:'TCP 客户端',server:'TCP 服务端',udp:'UDP',can:'CAN',hid:'USB HID'};
    window.RelayPage=class {
        constructor(post,toast) {
            this.post=post;
            this.toast=toast;
            this.live={};
            const root=document.getElementById('relay');
            root.innerHTML=`<section class="panel lab-panel">
                <header class="bar"><h2><i data-icon="relay"></i>转换与转发</h2><span class="tag" data-id="state"></span>
                    <span style="flex:1"></span><button class="quiet" data-id="clear">清零计数</button></header>
                <div class="lab-dual">
                 <div class="lab-sheet relay-form">
                  <div data-id="target" class="relay-grid">
                    <label>转发端<select data-id="mode"><option value="udp">UDP</option><option value="tcp">TCP 客户端</option><option value="mqtt">MQTT 客户端</option></select></label>
                    <label>方向<select data-id="direction"><option value="out">发往转发端</option><option value="in">回传当前连接</option><option value="both">双向转发</option></select></label>
                    <label>目标地址<input data-id="host" spellcheck="false" maxlength="253" value="127.0.0.1"></label>
                    <label>目标端口<input data-id="port" type="number" min="1" max="65535" value="9000"></label>
                    <label data-if="udp">本地 IPv4<input data-id="bind" value="127.0.0.1"></label>
                    <label data-if="udp">本地端口<input data-id="local" type="number" min="1" max="65535" value="9001"></label>
                    <label data-if="mqtt">用户名<input data-id="username" autocomplete="off" maxlength="255"></label>
                    <label data-if="mqtt">密码<input data-id="password" type="password" autocomplete="new-password" maxlength="255"></label>
                    <label data-if="mqtt">QoS<select data-id="qos"><option>0</option><option>1</option><option>2</option></select></label>
                    <label data-if="mqtt">传输<select data-id="tls"><option value="off">TCP</option><option value="on">TLS</option></select></label>
                    <label data-if="publish">发布主题<input data-id="topic" maxlength="512"></label>
                    <label data-if="subscribe">订阅主题<input data-id="subscribe" maxlength="512"></label>
                    <label data-if="return">当前 MQTT 回传主题<input data-id="mainTopic" maxlength="512"></label>
                    <label data-if="mqtt">MQTT 版本<select data-id="version"><option>3.1</option><option selected>3.1.1</option><option>5.0</option></select></label>
                  </div>
                  <div data-id="rules" class="relay-grid">
                    <label>输入分帧<select data-id="framing"><option value="packet">按接收批次</option><option value="line">按行 · LF / CRLF</option></select></label>
                    <label>输出行尾<select data-id="suffix"><option value="none">不追加</option><option value="lf">LF</option><option value="crlf">CRLF</option></select></label>
                    <label class="relay-wide">转换方式<select data-id="conversion">
                     <option value="raw">原样转发</option><option value="hex">字节 → HEX 文本</option><option value="unhex">HEX 文本 → 字节</option>
                     <option value="base64">Base64 编码</option><option value="unbase64">Base64 解码</option>
                     <option value="url">URL 百分号编码</option><option value="unurl">URL 百分号解码</option><option value="json">JSON 压缩</option></select></label>
                  </div>
                 </div>
                 <div class="lab-sheet relay-report">
                   <div class="relay-path"><strong data-id="from"></strong><span data-id="arrow"></span><strong data-id="to"></strong></div>
                   <div class="relay-metrics">
                    <div>已转发 · 帧<output data-id="forwarded"></output></div><div>已回传 · 帧<output data-id="returned"></output></div>
                    <div>输出字节<output data-id="bytes"></output></div><div>已丢弃 · 帧<output data-id="dropped"></output></div>
                   </div>
                   <div class="lab-note" data-id="hint"></div>
                   <div class="lab-error" role="alert" data-id="error"></div>
                   <button class="primary" data-id="run"></button>
                 </div>
                </div></section>`;
            setIcon(root.querySelector('i'),'relay');
            const q=this.q=id=>root.querySelector('[data-id="'+id+'"]');
            this.conditional=root.querySelectorAll('[data-if]');
            q('run').onclick=()=>{
                if(this.live.running) return post('relay',{action:'stop'});
                for(const field of root.querySelectorAll('input[type=number]')) {
                    if(!field.closest('[hidden]') && !field.reportValidity())return;
                }
                const params=this.settings();
                if(params.mode==='mqtt')Object.assign(params,{username:q('username').value,password:q('password').value});
                post('relay',{...params,action:'start'});
            };
            q('clear').onclick=()=>post('relay',{action:'clear'});
            q('mode').onchange=()=>{
                q('port').value=q('mode').value==='mqtt'?(q('tls').value==='on'?8883:1883):9000;
                this.draw();
            };
            q('tls').onchange=()=>{q('port').value=q('tls').value==='on'?8883:1883;};
            q('direction').onchange=()=>this.draw();
            this.draw();
        }
        enter() {this.post('relay',{action:'status'});}
        settings() {
            const val=id=>this.q(id).value;
            const mode=val('mode'),direction=val('direction');
            const safe=v=>/[@/?#\\]/.test(v)?'':v.trim();
            return {mode,direction,host:safe(val('host')),port:Number(val('port')),conversion:val('conversion'),
                suffix:val('suffix'),framing:val('framing'),mainTopic:val('mainTopic'),
                ...(mode==='udp'?{bind:safe(val('bind')),local:Number(val('local'))}:{}),
                ...(mode==='mqtt'?{version:val('version'),tls:val('tls')==='on',topic:direction==='in'?'':val('topic'),
                    subscribe:direction==='out'?'':val('subscribe'),qos:Number(val('qos'))}:{})};
        }
        receive(msg) {
            this.live=msg;
            if (msg.running) {
                for (const [key,value] of Object.entries(msg.route || {})) {
                    if(this.q(key)) this.q(key).value=key==='tls'?(value?'on':'off'):String(value);
                }
                for (const key of ['direction','mode','framing','suffix','conversion'])
                    if(msg[key]) this.q(key).value=msg[key];
                this.q('password').value='';
            }
            this.draw();
        }
        draw() {
            const s=this.live,q=this.q;
            const {mode,direction}=this.settings();
            const visible={udp:mode==='udp',mqtt:mode==='mqtt',publish:mode==='mqtt' && direction!=='in',
                subscribe:mode==='mqtt' && direction!=='out',return:s.source==='mqtt' && direction!=='out'};
            this.conditional.forEach(el=>el.hidden=!visible[el.dataset.if]);
            for(const group of ['target','rules'])for(const field of q(group).querySelectorAll('input,select'))field.disabled=!!s.running;
            q('state').textContent=s.running?(s.ready?'转发中':'连接中…'):'已停止';
            q('from').textContent=s.connected?sourceNames[s.source]||'当前连接':'当前窗口未连接';
            q('arrow').textContent={in:'←',out:'→',both:'⇄'}[direction];
            q('to').textContent=mode.toUpperCase();
            q('hint').textContent=!s.connected?'请先在同一窗口连接串口、蓝牙或网络通道。转发只处理启动后收到的数据。':
                '每帧最多 32 KiB。'+(mode==='udp'||s.source==='udp'?'UDP 只接收指定目标地址和端口的数据。':'')+
                (direction==='both'?'双向采用相同的转换规则。':'')+'请避免形成回路。';
            q('error').textContent=s.error||s.lastError||'';
            q('error').hidden=!q('error').textContent;
            for(const k of ['forwarded','returned','bytes','dropped']) q(k).textContent=(s[k]||0).toLocaleString();
            q('run').textContent=s.running?'停止转发':'启动转发';
            q('run').disabled=!s.connected&&!s.running;
            q('run').classList.toggle('lab-stop',!!s.running);
        }
    };
})();
