// The only executable input to the worker is the pinned, embedded OCCT runtime
// and the functions below. STEP bytes always travel separately via postMessage.
(() => {
    'use strict';

    // occt-import-js 0.0.23 uses three Embind call signatures. Provide static
    // adapters instead of constructing JavaScript functions at run time. The page
    // can instantiate WebAssembly without enabling eval or the Function constructor.
    function edaStepBinding(args) {
        const parameters = args.slice(0,-1).join(',');
        if (parameters === 'retType,argType0,argType1,emval_returnValue')
            return (ret,a,b,convert) => (obj,fn,destructors,ptr) =>
                convert(ret,destructors,fn.call(obj,a.readValueFromPointer(ptr),b.readValueFromPointer(ptr+8)));
        const common = 'humanName,throwBindingError,invoker,fn,runDestructors,retType,classParam,argType0,argType1';
        if (parameters === common)
            return (name,fail,call,fn,clean,ret,cls,a,b) => (x,y) =>
                ret.fromWireType(call(fn,a.toWireType(null,x),b.toWireType(null,y)));
        if (parameters === common+',argType2,arg0Wired_dtor')
            return (name,fail,call,fn,clean,ret,cls,a,b,c,release) => (x,y,z) => {
                const first = a.toWireType(null,x);
                try { return ret.fromWireType(call(fn,first,b.toWireType(null,y),c.toWireType(null,z))); }
                finally { release(first); }
            };
        throw Error('不支持的 STEP 解析器接口');
    }

    function stepWorker() {
        const decode = (buffer,at,base64) => {
            const text = atob(base64);
            if (at+text.length > buffer.length) throw Error();
            for (let i=0; i<text.length; ++i) buffer[at+i] = text.charCodeAt(i);
            return at+text.length;
        };
        self.onmessage = async ({data:{wasm,chunks,size}}) => {
            let reason = 'STEP 数据传输不完整，请重新加载';
            try {
                const bytes = new Uint8Array(size);
                let end = 0;
                for (const chunk of chunks) end = decode(bytes,end,chunk);
                if (end !== size) throw Error();
                chunks.length = 0;
                reason = '无法启动内置 STEP 解析器，请检查 WebView 的 WebAssembly 支持';
                const binary = new Uint8Array(wasm.length/4*3);
                const wasmBinary = binary.subarray(0,decode(binary,0,wasm));
                const reader = await occtimportjs({wasmBinary,print(){},printErr(){}});
                reason = 'STEP 解析失败，请检查文件是否完整或简化模型';
                const result = reader.ReadStepFile(bytes,{
                    linearUnit:'millimeter',linearDeflectionType:'bounding_box_ratio',
                    linearDeflection:0.001,angularDeflection:0.4
                });
                let mesh;
                try { mesh = edaStepMesh(result); }
                catch (e) { reason = e.message || reason; throw e; }
                self.postMessage({mesh},[mesh.positions.buffer,mesh.indices.buffer,mesh.colors.buffer]);
            } catch {
                self.postMessage({error:reason});
            }
        };
    }

    window.EdaStep = class EdaStep {
        constructor(send,finish) {
            this.send = send;
            this.finish = finish;
            this.chunks = [];
        }
        chunk({index,bytes}) {
            if (!this.chunks || this.size) return;
            if (index !== this.chunks.length || index >= 64 || typeof bytes !== 'string' ||
                !bytes.length || bytes.length > 1024*1024) this.chunks = null;
            else this.chunks.push(bytes);
        }
        parse(size) {
            if (!Number.isInteger(size) || size < 1 || size > 48*1024*1024 ||
                this.chunks?.length !== Math.ceil(size/(768*1024)))
                return this.done({error:'STEP 数据不完整或文件超过 48 MiB'});
            this.size = size;
            this.timeout = setTimeout(() => this.done({error:'STEP 解析超时，请简化模型后重试'}),45000);
            if (this.runtime) this.start();
            else this.send('stepRuntime');
        }
        load({ok,glue,wasm,message}) {
            if (!this.size || this.worker) return;
            if (!ok || !glue || !wasm) return this.done({error:message || '无法加载 STEP 解析器'});
            // Keep a single copy per window. A new worker is used for each model
            // so closing or retrying always releases the entire OCCT heap.
            const source = glue.replaceAll('newFunc(Function,','edaStepBinding(');
            const script = new Blob([edaStepBinding.toString(),'\n',edaStepMesh.toString(),'\n',
                source,'\n;(',stepWorker.toString(),')();'],{type:'text/javascript'});
            this.runtime = {script,wasm};
            this.start();
        }
        start() {
            try {
                this.url = URL.createObjectURL(this.runtime.script);
                const worker = this.worker = new Worker(this.url);
                worker.onmessage = e => this.done(e.data);
                worker.onmessageerror = worker.onerror = () => this.done({error:'STEP 解析器运行失败，请重试'});
                worker.postMessage({wasm:this.runtime.wasm,chunks:this.chunks,size:this.size});
                this.chunks = [];
            } catch {
                this.done({error:'无法启动 STEP 后台解析，请检查 WebView 运行环境'});
            }
        }
        done({mesh,error}) {
            this.cancel();
            this.finish(mesh ? {ok:true,mesh} : {ok:false,message:error});
        }
        cancel() {
            clearTimeout(this.timeout);
            if (this.worker) {
                this.worker.onmessage = this.worker.onmessageerror = this.worker.onerror = null;
                this.worker.terminate();
            }
            if (this.url) URL.revokeObjectURL(this.url);
            this.worker = this.url = null;
            this.chunks = [];
            this.size = 0;
        }
    };
})();
