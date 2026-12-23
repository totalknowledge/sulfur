#define _POSIX_C_SOURCE 200809L

#include "script_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
/* The binding opens with "var __sulfur_script = (()=>{const valueNodes=N;", where N is the Script's node budget. */
static const char prelude_start[] =
    "const g=globalThis, fields=new Map(), out=new Map();"
    "const own=Object.defineProperty, array=Array.isArray, apply=Reflect.apply;"
    "const nodes=new WeakMap(), handles=new Map(), tuples=new WeakMap();"
    "const unwrap=node=>{if(!nodes.has(node))throw new TypeError('Expected authorized X3D node');return nodes.get(node);};"
    "const elements=v=>tuples.get(v)??v;"
    "const arith=(name,fallback,a,b)=>{"
    "if(a!=null&&typeof a[name]==='function')return a[name](b);"
    "if(name==='add'&&typeof a!=='string'&&b!=null&&typeof b.add==='function')return b.add(a);"
    "if(name==='multiply'&&typeof a==='number'&&b!=null&&typeof b.multiply==='function')return b.multiply(a);"
    "return fallback(a,b);};"
    "own(g,'__sulfur_add',{value:(a,b)=>arith('add',(x,y)=>x+y,a,b)});"
    "own(g,'__sulfur_sub',{value:(a,b)=>arith('subtract',(x,y)=>x-y,a,b)});"
    "own(g,'__sulfur_mul',{value:(a,b)=>arith('multiply',(x,y)=>x*y,a,b)});"
    "own(g,'__sulfur_div',{value:(a,b)=>arith('divide',(x,y)=>x/y,a,b)});"
    "own(g,'__sulfur_mix',{value:(start,end,base,scale)=>{"
    "const s=elements(start),e=elements(end),o=elements(base);"
    "if(!array(s)||!array(e)||!array(o)||typeof scale!=='number')return start+(end-base)*scale;"
    "return tuple(s.length===4?'SFColorRGBA':'SFColor',s.map((c,i)=>{"
    "const next=c+((e[i]??0)-(o[i]??0))*scale;return Math.min(1,Math.max(0,next));}),noop);}});"
    "function wire(v){if(nodes.has(v))return unwrap(v);"
    "const value=elements(v);return array(value)?Array.from(value,wire):value;}"
    "const sai=(op,args)=>g.__sulfur_sai(op,wire(args));"
    "function print(values){sai('print',[values.map(String).join(' ')]);}"
    "function nodeRef(token){if(token===null)return null;if(handles.has(token))return handles.get(token);"
    "const type=()=>sai('nodeName',[unwrap(node)]);"
    "const methods={getNodeName:type,equals(other){return nodes.get(other)===unwrap(node);},"
    "getNodeType(){type();return Object.freeze([X3DConstants.X3DNode]);},"
    "getFieldDefinitions(){return Object.freeze(sai('nodeFields',[unwrap(node)]).map("
    "([name,accessType,dataType])=>Object.freeze({name,accessType,dataType})));},"
    "toVRMLString(){return type()+' {}';},toXMLString(){return '<'+type()+'/>';},"
    "dispose(){unwrap(node);nodes.delete(node);handles.delete(token);}};"
    "const node=new Proxy(Object.create(null),{get(_,name){"
    "if(Object.hasOwn(methods,name))return methods[name];"
    "if(typeof name!=='string')return undefined;"
    "const [kind,value]=sai('read',[unwrap(node),name]);"
    "const incoming=kind==='SFNode'?nodeRef(value):kind==='MFNode'?value.map(nodeRef):value;"
    "return field(kind,incoming,noop);},set(_,name,value){"
    "sai('write',[unwrap(node),name,value]);return true;}});nodes.set(node,token);handles.set(token,node);return node;}"
    "const unsupported=name=>function(){return sai('unsupported',[name]);};"
    "const scene=Object.freeze({get worldURL(){return sai('worldURL',[]);},"
    "get specificationVersion(){return sai('specificationVersion',[]);},encoding:'XML',"
    "getMetaData(name){return sai('meta',[name]);},getNamedNode(name){return nodeRef(sai('named',[name]));},"
    "createProto:unsupported('X3DExecutionContext.createProto'),"
    "getImportedNode:unsupported('X3DExecutionContext.getImportedNode'),"
    "getExportedNode:unsupported('X3DScene.getExportedNode')});";

static const char prelude_browser[] =
    "let description='';"
    "own(g,'Browser',{value:Object.freeze({name:'Sulfur',get version(){return sai('version',[]);},"
    "currentScene:scene,currentSpeed:0,currentFrameRate:0,"
    "get description(){return description;},set description(value){description=String(value);},"
    "getName(){return this.name;},getVersion(){return this.version;},"
    "getCurrentSpeed(){return this.currentSpeed;},getCurrentFrameRate(){return this.currentFrameRate;},"
    "setDescription(value){this.description=value;},"
    "getWorldURL(){return scene.worldURL;},getCurrentTime(){return sai('time',[]);},"
    "print(...values){print(values);},println(...values){print(values);},"
    "getResource(identity){return sai('resource',[identity]);},"
    "createNode(type,parent){return nodeRef(sai('create',[type,unwrap(parent)]));},"
    "removeNode(node){sai('remove',[unwrap(node)]);},"
    "addRoute(from,output,to,input){return sai('route',[unwrap(from),output,unwrap(to),input]);},"
    "deleteRoute(route){sai('unroute',[route]);},"
    "createX3DFromURL:unsupported('Browser.createX3DFromURL'),"
    "createX3DFromString:unsupported('Browser.createX3DFromString'),"
    "replaceWorld:unsupported('Browser.replaceWorld'),loadURL:unsupported('Browser.loadURL'),"
    "createVrmlFromString:unsupported('Browser.createVrmlFromString'),"
    "createVrmlFromURL:unsupported('Browser.createVrmlFromURL'),"
    "addBrowserListener:unsupported('Browser.addBrowserListener'),"
    "removeBrowserListener:unsupported('Browser.removeBrowserListener'),"
    "importDocument:unsupported('Browser.importDocument')})});"
    "own(g,'print',{value:(...values)=>print(values),configurable:true,writable:true});"
    "const identity=n=>Array.from({length:n*n},(_,i)=>+(i%(n+1)===0));"
    "const defaults={SFBool:false,SFInt32:0,SFFloat:0,SFDouble:0,SFString:'',SFTime:-1,SFNode:null,"
    "SFVec2f:[0,0],SFVec2d:[0,0],SFVec3f:[0,0,0],SFVec3d:[0,0,0],SFVec4f:[0,0,0,0],SFVec4d:[0,0,0,0],"
    "SFColor:[0,0,0],SFColorRGBA:[0,0,0,0],SFRotation:[0,0,1,0],SFImage:[0,0,0],"
    "SFMatrix3f:identity(3),SFMatrix3d:identity(3),SFMatrix4f:identity(4),SFMatrix4d:identity(4)};"
    "const classes=new Map();";

static const char prelude_fields[] =
    "function scalar(type,value){"
    "if(type==='SFNode'?value===null||nodes.has(value):"
    "type==='SFInt32'?Number.isInteger(value)&&value>=-2147483648&&value<=2147483647:"
    "typeof defaults[type]==='number'?Number.isFinite(value):typeof value===typeof defaults[type])return value;"
    "throw new TypeError('Invalid '+type+' value');}"
    "const index=k=>typeof k==='string'&&/^(0|[1-9][0-9]*)$/.test(k)?Number(k):-1;"
    "function image(value,changed){"
    "if(!array(value)||value.length<3)throw new TypeError('Invalid SFImage');"
    "let [width,height,comp]=value, count=width*height;"
    "if(![width,height,comp].every(Number.isInteger)||width<0||height<0||comp<0||comp>4||"
    "(width===0||height===0||comp===0)&&(width!==0||height!==0||comp!==0)||"
    "count>2045||value.length!==count+3)throw new RangeError('Invalid SFImage dimensions or pixel count');"
    "const pixel=v=>{if(!Number.isInteger(v)||v<-2147483648||v>4294967295||"
    "(v>>>0)>=2**(8*comp))throw new RangeError('Invalid SFImage pixel');return (v>>>0)|0;};"
    "const result=[width,height,comp,...value.slice(3).map(pixel)], pixels=result.slice(3);"
    "Object.setPrototypeOf(result,classes.get('SFImage').prototype);"
    "Object.setPrototypeOf(pixels,classes.get('MFInt32').prototype);"
    "const data=new Proxy(pixels,{set(target,key,v){const i=index(key);"
    "if(key==='length'||i<0||i>=count)throw new RangeError('Fixed SFImage size');"
    "result[i+3]=target[i]=pixel(v);changed();return true;}});"
    "function dimensions(i,v){"
    "if(!Number.isInteger(v)||v<0||v>2147483647||i===2&&v>4)throw new RangeError('Invalid SFImage dimension');"
    "const next=result.slice(0,3);next[i]=v;const size=next[0]*next[1];"
    "if(size>valueNodes-3)throw new RangeError('SFImage pixel limit');"
    "result[i]=v;[width,height,comp]=next;count=size;result.length=count+3;pixels.length=count;"
    "const mask=2**(8*comp)-1;"
    "for(let p=0;p<count;p++)result[p+3]=pixels[p]=(pixels[p]??0)&mask;changed();}"
    "for(const [name,i] of Object.entries({width:0,height:1,comp:2,x:0,y:1}))"
    "own(result,name,{get(){return result[i];},set(v){dimensions(i,v);}});"
    "own(result,'array',{get(){return data;},set(values){"
    "if(!array(values)||values.length!==count)throw new RangeError('Invalid SFImage pixel count');"
    "const next=Array.from(values,pixel);for(let i=0;i<count;i++)result[i+3]=pixels[i]=next[i];changed();}});"
    "return new Proxy(result,{set(target,key,v,receiver){"
    "if(key==='length'||index(key)>=0)throw new TypeError('Use SFImage.array to update pixels');"
    "return Reflect.set(target,key,v,receiver);}});}";

static const char prelude_arrays[] =
    "function tuple(type,value,changed){"
    "const expected=defaults[type];"
    "value=elements(value);"
    "if(!array(value)||value.length!==expected.length)throw new TypeError('Invalid '+type+' tuple');"
    "const component=v=>{if(!Number.isFinite(v)||(type.startsWith('SFColor')&&(v<0||v>1)))"
    "throw new TypeError('Invalid '+type+' component');return v;};"
    "const components=Array.from(value,component), result=Object.create(classes.get(type).prototype);"
    "const keys=type.startsWith('SFColor')?['r','g','b','a']:"
    "type==='SFRotation'?['x','y','z','angle']:['x','y','z','w'];"
    "for(let i=0;i<expected.length;i++){"
    "const property={get(){return components[i];},set(v){components[i]=component(v);changed();}};"
    "own(result,i,property);if(i<keys.length&&expected.length<=4)own(result,keys[i],property);}"
    "own(result,Symbol.iterator,{value(){return components[Symbol.iterator]();}});"
    "tuples.set(result,components);"
    "if(type.startsWith('SFVec')){"
    "for(const method of ['add','subtract','multiply','divide','negate','normalize','cross'])"
    "if(method!=='cross'||expected.length===3)own(result,method,{value(...args){"
    "return tuple(type,sai('vector',[method,this,...args]),noop);}});"
    "for(const method of ['dot','length'])own(result,method,{value(...args){return sai('vector',[method,this,...args]);}});}"
    "if(type==='SFRotation'){"
    "for(const method of ['multiply','inverse','slerp'])own(result,method,{value(...args){"
    "return tuple(type,sai('math',[method,this,...args]),noop);}});"
    "own(result,'getAxis',{value(){return tuple('SFVec3f',[this[0],this[1],this[2]],noop);}});"
    "own(result,'setAxis',{value(v){const axis=tuple('SFVec3f',v,noop);for(let i=0;i<3;i++)this[i]=axis[i];}});"
    "const rotate=v=>tuple('SFVec3f',sai('math',['multVec',result,v]),noop);"
    "own(result,'multVec',{value:rotate});own(result,'multiVec',{value:rotate});}"
    "if(type.startsWith('SFColor')){"
    "colorArithmetic(result,type,components);"
    "own(result,'getHSV',{value(){return sai('getHSV',components.slice(0,3));}});"
    "own(result,'setHSV',{value(h,s,v){const rgb=sai('setHSV',[h,s,v]);"
    "for(let i=0;i<3;i++)components[i]=rgb[i];changed();}});}"
    "if(type.startsWith('SFMatrix')){"
    "for(const method of ['inverse','transpose','multLeft','multRight'])"
    "own(result,method,{value(...args){return tuple(type,sai('matrix',[method,this,...args]),noop);}});"
    "const vector='SFVec'+(expected.length===9?'2':'3')+type.at(-1);"
    "for(const method of ['multVecMatrix','multMatrixVec'])own(result,method,{value(arg){"
    "return tuple(vector,sai('matrix',[method,this,arg]),noop);}});}"
    "return Object.preventExtensions(result);}"
    "function field(type,value,changed){"
    "if(type.startsWith('SF'))return type==='SFImage'?image(value,changed):"
    "array(defaults[type])?tuple(type,value,changed):scalar(type,value);"
    "if(!array(value))throw new TypeError('Invalid '+type+' value');"
    "const element='S'+type.slice(1), initial=defaults[element], compound=array(initial);"
    "const limit=Math.floor(valueNodes/(compound?initial.length:1));"
    "const item=(v,notify=changed)=>field(element,v,notify);"
    "const items=[];Object.setPrototypeOf(items,classes.get(type).prototype);"
    "function resize(length){if(!Number.isInteger(length)||length<0||length>limit)"
    "throw new RangeError(type+' length limit');"
    "while(items.length<length)items.push(item(initial));items.length=length;}"
    "resize(value.length);for(let i=0;i<value.length;i++)items[i]=item(value[i]);"
    "return new Proxy(items,{get(target,key,receiver){const i=index(key);"
    "if(compound&&i>=target.length&&i<limit){"
    "const pending=item(initial,()=>{if(i>=target.length){resize(i+1);target[i]=pending;}"
    "else if(target[i]!==pending)return;changed();});return pending;}"
    "return Reflect.get(target,key,receiver);},set(target,key,v){const i=index(key);"
    "if(key==='length'){resize(v);changed();return true;}"
    "if(i<0)return Reflect.set(target,key,v);"
    "const inserted=item(v);if(i>=target.length)resize(i+1);target[i]=inserted;changed();return true;}});}"
    "const noop=()=>{};";

static const char prelude_dispatch[] =
    "for(const [single,initial] of Object.entries(defaults)){"
    "const multi='M'+single.slice(1);"
    "const mf=function(...values){return field(multi,values,noop);};"
    "Object.setPrototypeOf(mf.prototype,Array.prototype);"
    "own(mf.prototype,'toString',{value(){return this.join(' ');}});classes.set(multi,mf);own(g,multi,{value:mf});"
    "if(!array(initial))continue;"
    "const sf=function(...values){"
    "if(single==='SFImage')return image(values.length===0?initial:"
    "array(values[3])?[...values.slice(0,3),...values[3]]:values,noop);"
    "if(single==='SFRotation'&&array(elements(values[0]))&&values.length===2){"
    "values=array(elements(values[1]))?sai('math',['fromDirections',values[0],values[1]]):[...values[0],values[1]];}"
    "if(values.length===1&&array(elements(values[0])))values=elements(values[0]);"
    "if(values.length>initial.length)throw new TypeError('Too many '+single+' components');"
    "return tuple(single,initial.map((v,i)=>i<values.length?values[i]:v),noop);};"
    "if(single==='SFImage')Object.setPrototypeOf(sf.prototype,Array.prototype);"
    "own(sf.prototype,'toString',{value(){return Array.prototype.join.call(elements(this),' ');}});"
    "classes.set(single,sf);own(g,single,{value:sf});}";

static const char prelude_matrix[] =
    "for(const size of [3,4]){"
    "const create=(value,klass)=>{const result=Object.create(klass.prototype);"
    "const components=elements(new g['SFMatrix'+size+'f'](value));"
    "tuples.set(result,components);"
    "for(let row=0;row<size;row++){const entries=Object.create(null);"
    "for(let col=0;col<size;col++){const at=row*size+col;"
    "own(entries,col,{get(){return components[at];},set(v){"
    "if(!Number.isFinite(v))throw new TypeError('Invalid matrix element');components[at]=v;}});}"
    "own(result,row,{value:Object.freeze(entries)});}"
    "for(const method of ['inverse','transpose','multLeft','multRight'])own(result,method,{value(...args){"
    "return create(sai('matrix',[method,this,...args]),klass);}});"
    "for(const method of ['multVecMatrix','multMatrixVec'])own(result,method,{value(arg){"
    "return tuple('SFVec'+(size-1)+'f',sai('matrix',[method,this,arg]),noop);}});"
    "if(size===4)own(result,'setTransform',{value(...args){"
    "const fitted=sai('matrixTransform',args);for(let i=0;i<16;i++)components[i]=fitted[i];}});"
    "return Object.preventExtensions(result);};"
    "const matrix=function(...args){return create(args.length===1&&array(elements(args[0]))?"
    "elements(args[0]):args.length?args:identity(size),matrix);};"
    "own(matrix.prototype,'toString',{value(){return elements(this).join(' ');}});"
    "own(g,'Matrix'+size,{value:matrix});own(g,'X3DMatrix'+size,{value:matrix});"
    "if(size===4)own(g,'VrmlMatrix',{value:matrix});}";

static const char prelude_color[] =
    "function colorArithmetic(result,type,components){"
    "const apply=(op,v)=>{const right=typeof v==='number'?v:elements(v);const scale=typeof right==='number';"
    "return tuple(type,components.map((c,i)=>{const b=scale?right:right[i]??0;"
    "const next=op==='add'?c+b:op==='sub'?c-b:op==='mul'?c*b:c/b;"
    "return Math.min(1,Math.max(0,next));}),noop);};"
    "own(result,'add',{value(v){return apply('add',v);}});"
    "own(result,'subtract',{value(v){return apply('sub',v);}});"
    "own(result,'multiply',{value(v){return apply('mul',v);}});"
    "own(result,'divide',{value(v){return apply('div',v);}});}" ;

static const char prelude_events[] =
    "let baseline=new Set();"
    "function bound(f,value){const copy=field(f.type,value,()=>{"
    "if(f.value===copy&&(f.access===2||f.access===3))out.set(f.name,copy);});return copy;}"
    "const fromWire=(type,v)=>type==='SFNode'?nodeRef(v):type==='MFNode'?v.map(nodeRef):v;"
    "const token=node=>node===null?null:unwrap(node);"
    "const toWire=(type,v)=>type==='SFNode'?token(v):type==='MFNode'?v.map(token):wire(v);"
    "function install([fieldsIn,constants]){own(g,'X3DConstants',{value:Object.freeze(Object.fromEntries(constants))});"
    "for(const [name,access,value,type] of fieldsIn){"
    "const f={name,access,type}; fields.set(name,f);if(access===1)continue;"
    "f.value=bound(f,fromWire(type,value));"
    "own(g,name,{get(){return f.value},set(v){f.value=bound(f,v);"
    "if(access===2||access===3)out.set(name,f.value)},configurable:false});}"
    "baseline=new Set(Object.getOwnPropertyNames(g));return null;}"
    "function dispatch(name,value,time){const f=fields.get(name);"
    "if(f)value=fromWire(f.type,value);"
    "if(f&&f.access===3)f.value=bound(f,value);"
    "const callback=g[f&&f.access===3?'set_'+name:name];"
    "if(typeof callback==='function')apply(callback,g,f?[f.access===3?f.value:field(f.type,value,noop),time]:[time]);"
    "const changed=Array.from(out,([name,value])=>[name,toWire(fields.get(name).type,value)]);out.clear();"
    "changed.push(['\\0state',state()]);"
    "return name==='initialize'?[changed,typeof g.prepareEvents==='function']:changed;}"
    "function plain(v,d){if(v===null||typeof v==='boolean'||typeof v==='number'||typeof v==='string')return true;"
    "if(d>32||typeof v!=='object')return false;if(ArrayBuffer.isView(v))return true;"
    "if(Array.isArray(v))return v.every(x=>plain(x,d+1));const p=Object.getPrototypeOf(v);"
    "return (p===Object.prototype||p===null)&&Object.values(v).every(x=>plain(x,d+1));}"
    "function state(){const rows=[],skipped=[];let hook=null;"
    "for(const name of Object.keys(g)){if(baseline.has(name))continue;const v=g[name];"
    "if(typeof v==='function'||v===undefined)continue;if(plain(v,0))rows.push([name,v]);else skipped.push(name);}"
    "if(typeof g.sulfur_capture_state==='function'){try{hook=g.sulfur_capture_state();}catch(e){hook=undefined;}"
    "if(hook===undefined||!plain(hook,0)){hook=null;skipped.push('sulfur_capture_state');}}"
    "return [Array.from(fields.values()).filter(f=>f.access!==1).map(f=>[f.name,toWire(f.type,f.value)]),rows,hook,skipped];}"
    "function restore([values,variables,hook]){for(const [name,value] of values){const f=fields.get(name);"
    "if(f&&f.access!==1)f.value=bound(f,fromWire(f.type,value));}"
    "for(const [name,value] of variables)g[name]=value;"
    "if(hook!==null&&typeof g.sulfur_restore_state==='function')g.sulfur_restore_state(hook);out.clear();"
    "return [[['\\0state',state()]],typeof g.prepareEvents==='function'];}"
    "return {install,dispatch,restore};})();";

#endif
enum phase {START, BOOT, BROKER, FIELDS, SOURCE, INITIALIZE, IDLE, PREPARE, INPUT, PROCESSED, RESTORE, SHUTDOWN, FINISHING,
    FAILED};

typedef struct pending_input {
    struct pending_input *next;
    sulfur_embed_value value;
    sulfur_event_cascade *cascade;
    const char *name;
    double timestamp;
    uint64_t order;
    size_t bytes;
} pending_input;

struct x3d_script {
    sulfur_sandbox *worker;
    sulfur_embed_sandbox_broker *broker;
    sulfur_event_context *events;
    sulfur_event_cascade *cascade, *prepare_cascade, *shutdown_cascade;
    sulfur_embed_value fields, state, restore;
    sulfur_embed_binding binding;
    const x3d_script_source *source;
    const char *document_origin;
    sulfur_x3d_script_permission_function allow_script;
    void *permission_user;
    const char *callback;
    pending_input *head, *tail;
    double timestamp, shutdown_at;
    double prepared_time, processed_time, prepare_requested_at;
    uint64_t request_timeout, deadline, running_order;
    sulfur_embed_value_limits values;
    size_t pending_bytes, pending_limit;
    uint32_t node;
    enum phase phase;
    bool processed, waiting, closing, prepared, processed_at_time, prepares, prepare_requested;
    bool has_state, restore_pending;
};

#ifndef _WIN32
static uint64_t now(void)
{
    struct timespec clock = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &clock);
    return (uint64_t)clock.tv_sec * UINT64_C(1000000000) + (uint64_t)clock.tv_nsec;
}

static void worker_ready(sulfur_sandbox *sandbox,sulfur_sandbox_state state,void *user)
{
    (void)sandbox;
    (void)state;
    (void)user;
}

static sulfur_event_cascade *callback_cascade(const x3d_script *script)
{
    if (script->phase == PREPARE) {
        if (script->prepare_cascade != NULL) return script->prepare_cascade;
        if (script->head != NULL && script->head->timestamp == script->timestamp) return script->head->cascade;
    }
    if (script->phase == SHUTDOWN) return script->shutdown_cascade;
    return script->phase == INPUT || script->phase == PROCESSED ? script->cascade : NULL;
}

struct script_broker_request {
    sulfur_embed_sandbox_broker *broker;
    const void *request;
    void *reply;
    size_t request_size, capacity, *reply_size;
    sulfur_status status;
};

static void broker_in_cascade(void *user)
{
    struct script_broker_request *request = user;
    request->status = sulfur_embed_sandbox_broker_handle(request->request,request->request_size,
        request->reply,request->capacity,request->reply_size,request->broker);
}

static sulfur_status script_broker(const void *request,size_t request_size,void *reply,
    size_t capacity,size_t *reply_size,void *user)
{
    const x3d_script *script = user;
    struct script_broker_request work = {script->broker,request,reply,request_size,capacity,reply_size,
        SULFUR_STATUS_INVALID_ARGUMENT};
    sulfur_event_in_cascade(script->events,callback_cascade(script),broker_in_cascade,&work);
    return work.status;
}

#endif
sulfur_status x3d_script_create(const sulfur_x3d_script_configuration *config, const x3d_script_source *source,
    const char *document_origin, sulfur_x3d_script_permission_function allow_script, void *permission_user,
    const sulfur_embed_value *fields, const sulfur_embed_binding *binding, sulfur_embed_sandbox_broker *broker,
    sulfur_event_context *events, uint32_t node, double initialization_time, x3d_script **out)
{
    *out = NULL;
#ifdef _WIN32
    (void)config; (void)source; (void)document_origin; (void)allow_script; (void)permission_user;
    (void)fields; (void)binding; (void)broker; (void)events; (void)node; (void)initialization_time;
    return SULFUR_STATUS_UNSUPPORTED;
#else
    sulfur_execution_policy defaults;
    sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &defaults);
    sulfur_execution_policy policy = config->policy == NULL ? defaults : *config->policy;
    if (policy.mode != SULFUR_EXECUTION_SANDBOXED) return SULFUR_STATUS_UNSUPPORTED;
    x3d_script *script = calloc(1, sizeof(*script));
    if (script == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    script->source = source;
    script->document_origin = document_origin;
    script->allow_script = allow_script;
    script->permission_user = permission_user;
    script->events = events;
    script->timestamp = initialization_time;
    script->broker = broker;
    script->node = node;
    sulfur_execution_policy_value_limits(&policy, &script->values);
    script->pending_limit = script->values.max_encoded_bytes < policy.limits.memory_bytes / 2 ?
        script->values.max_encoded_bytes : policy.limits.memory_bytes / 2;
    if (policy.lifetime == SULFUR_EXECUTION_PERSISTENT) {
        const uint64_t timeout = config->request_timeout_ns;
        if (timeout != 0 && timeout < policy.session.request_wall_ns) {
            policy.session.request_wall_ns = timeout;
        }
        if (timeout != 0 && timeout < policy.session.startup_wall_ns) {
            policy.session.startup_wall_ns = timeout;
        }
    } else {
        script->request_timeout = config->request_timeout_ns != 0 ? config->request_timeout_ns : UINT64_C(2000000000);
    }
    if (binding != NULL) script->binding = *binding;
    sulfur_status status = sulfur_embed_value_retain(fields, &script->fields);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_sandbox_create(config->worker_path, &policy, &script->worker, NULL);
    if (status == SULFUR_STATUS_SUCCESS && broker != NULL)
        status = sulfur_sandbox_set_broker(script->worker,script_broker,script);
    if (status == SULFUR_STATUS_SUCCESS && config->event_loop != NULL)
        status = sulfur_sandbox_attach(script->worker,config->event_loop,worker_ready,NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        x3d_script_destroy(script);
        return status;
    }
    script->deadline = now() + script->request_timeout;
    *out = script;
    return SULFUR_STATUS_SUCCESS;
#endif
}

double x3d_script_timestamp(const x3d_script *script)
{
    return script->timestamp;
}

static void pop(x3d_script *script)
{
    pending_input *input = script->head;
    script->head = input->next;
    if (script->head == NULL) script->tail = NULL;
    script->pending_bytes -= input->bytes;
    sulfur_embed_value_release(&input->value);
    sulfur_event_release_cascade(script->events,input->cascade);
    free(input);
}

void x3d_script_destroy(x3d_script *script)
{
    if (script == NULL) return;
#ifndef _WIN32
    sulfur_sandbox_destroy(script->worker);
#endif
    while (script->head != NULL) pop(script);
    sulfur_event_release_cascade(script->events,script->cascade);
    sulfur_event_release_cascade(script->events,script->prepare_cascade);
    sulfur_event_release_cascade(script->events,script->shutdown_cascade);
    sulfur_embed_value_release(&script->fields);
    sulfur_embed_value_release(&script->state);
    sulfur_embed_value_release(&script->restore);
    free(script);
}

/* The script's persistent fields as [name, value] rows, as last reported by the worker or restored. */
sulfur_status x3d_script_get_state(const x3d_script *script, const sulfur_embed_value **state)
{
    if (script == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = script->restore_pending ? &script->restore : script->has_state ? &script->state : NULL;
    return *state != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

/* Installs persistent field values without running initialize again or emitting events. */
sulfur_status x3d_script_set_state(x3d_script *script, const sulfur_embed_value *state)
{
    if (script == NULL || state == NULL || state->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (script->phase == FAILED || script->closing) return SULFUR_STATUS_UNSUPPORTED;
    sulfur_embed_value copy = {0}, retained = {0};
    sulfur_status status = sulfur_embed_value_retain(state, &copy);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_value_retain(state, &retained);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_release(&copy);
        return status;
    }
    sulfur_embed_value_release(&script->restore);
    sulfur_embed_value_release(&script->state);
    script->restore = copy;
    script->state = retained;
    script->has_state = script->restore_pending = true;
    return SULFUR_STATUS_SUCCESS;
}

void x3d_script_shutdown(x3d_script *script, double timestamp)
{
    if (script == NULL || script->phase == FAILED || script->closing) return;
    script->closing = true;
    script->shutdown_at = timestamp;
    script->shutdown_cascade = sulfur_event_capture_cascade(script->events);
    while (script->head != NULL) pop(script);
    if (script->phase < IDLE) {
#ifndef _WIN32
        sulfur_sandbox_cancel(script->worker);
#endif
        script->phase = FAILED;
    }
}

bool x3d_script_pending(const x3d_script *script)
{
    return script != NULL && script->phase != FAILED &&
        (script->phase != IDLE || script->head != NULL || script->processed || script->closing || script->prepare_requested);
}

bool x3d_script_initializing(const x3d_script *script)
{
    return script != NULL && script->phase < IDLE;
}

double x3d_script_cascade_time(const x3d_script *script)
{
    if (!x3d_script_available(script)) return INFINITY;
    if (script->processed || script->phase == INPUT || script->phase == PREPARE || script->phase == PROCESSED)
        return script->timestamp;
    if (script->prepare_requested) return script->prepare_requested_at;
    return script->head != NULL ? script->head->timestamp : INFINITY;
}

bool x3d_script_ordinary_pending(const x3d_script *script,double time)
{
    return x3d_script_available(script) &&
        (((script->phase == INPUT || script->phase == PREPARE) && script->timestamp == time) ||
        (script->prepare_requested && script->prepare_requested_at == time) ||
        (script->head != NULL && script->head->timestamp == time));
}

uint64_t x3d_script_input_order(const x3d_script *script,double time)
{
    if (!x3d_script_available(script)) return UINT64_MAX;
    if ((script->phase == INPUT || script->phase == PREPARE) && script->timestamp == time && script->running_order != 0)
        return script->running_order;
    return script->head != NULL && script->head->timestamp == time ? script->head->order : UINT64_MAX;
}

bool x3d_script_preparing(const x3d_script *script)
{
    return x3d_script_available(script) && (script->prepare_requested || script->phase == PREPARE);
}

bool x3d_script_available(const x3d_script *script)
{
    return script != NULL && script->phase != FAILED && !script->closing;
}

bool x3d_script_in_shutdown(const x3d_script *script)
{
    return script != NULL && script->phase == SHUTDOWN;
}

bool x3d_script_prepares(const x3d_script *script)
{
    return x3d_script_available(script) && script->prepares;
}

bool x3d_script_request_prepare(x3d_script *script,double time)
{
    if (!x3d_script_prepares(script) || (script->prepared && script->prepared_time == time)) return false;
    if (script->prepare_requested) return true;
    script->prepare_requested = true;
    script->prepare_requested_at = time;
    script->prepare_cascade = sulfur_event_capture_cascade(script->events);
    return true;
}

sulfur_status x3d_script_input(x3d_script *script, const char *name, const sulfur_embed_value *value,double time,uint64_t order)
{
    if (!x3d_script_available(script)) return SULFUR_STATUS_SUCCESS;
    /* Inputs are measured and copied under the script's value budget. Queued inputs, including their queue
     * entries, together may not exceed what one request to the worker can carry. */
    size_t size;
    sulfur_status status = sulfur_embed_value_encode_with_limits(value, &script->values, NULL, 0, &size);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (size > SIZE_MAX - sizeof(pending_input)) return SULFUR_STATUS_INVALID_RANGE;
    size += sizeof(pending_input);
    if (size > script->pending_limit - script->pending_bytes) return SULFUR_STATUS_RESOURCE_BUSY;
    pending_input *input = calloc(1, sizeof(*input));
    if (input == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    status = sulfur_embed_value_retain_with_limits(value, &script->values, &input->value);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(input);
        return status;
    }
    input->name = name;
    input->cascade = sulfur_event_capture_cascade(script->events);
    input->timestamp = time;
    input->order = order;
    input->bytes = size;
    if (script->tail != NULL && script->tail->timestamp > time) {
        pending_input **slot = &script->head;
        while (*slot != NULL && (*slot)->timestamp <= time) slot = &(*slot)->next;
        input->next = *slot;
        *slot = input;
    } else {
        if (script->tail != NULL) script->tail->next = input;
        else script->head = input;
        script->tail = input;
    }
    script->pending_bytes += size;
    return SULFUR_STATUS_SUCCESS;
}

#ifndef _WIN32
static bool script_ident_start(char value)
{
    return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') || value == '_' || value == '$';
}

static bool script_ident(char value)
{
    return script_ident_start(value) || (value >= '0' && value <= '9');
}

static void script_skip_space(const char *code, size_t length, size_t *cursor)
{
    while (*cursor < length && (code[*cursor] == ' ' || code[*cursor] == '\t' || code[*cursor] == '\n' || code[*cursor] == '\r'))
        ++*cursor;
}

static bool script_take_ident(const char *code, size_t length, size_t *cursor, size_t *begin, size_t *end)
{
    script_skip_space(code, length, cursor);
    if (*cursor >= length || !script_ident_start(code[*cursor])) return false;
    *begin = *cursor;
    while (*cursor < length && script_ident(code[*cursor])) ++*cursor;
    *end = *cursor;
    return true;
}

static bool script_take_index(const char *code, size_t length, size_t *cursor, size_t *begin, size_t *end)
{
    size_t name_begin, name_end, at = *cursor;
    if (!script_take_ident(code, length, &at, &name_begin, &name_end)) return false;
    script_skip_space(code, length, &at);
    if (at >= length || code[at] != '[') return false;
    ++at;
    script_skip_space(code, length, &at);
    if (at >= length || !(script_ident_start(code[at]) || (code[at] >= '0' && code[at] <= '9'))) return false;
    while (at < length && script_ident(code[at])) ++at;
    script_skip_space(code, length, &at);
    if (at >= length || code[at] != ']') return false;
    *begin = *cursor;
    *end = at + 1;
    *cursor = *end;
    return true;
}

static bool script_take_char(const char *code, size_t length, size_t *cursor, char expected)
{
    script_skip_space(code, length, cursor);
    if (*cursor >= length || code[*cursor] != expected) return false;
    ++*cursor;
    return true;
}

static bool script_append(char **out, size_t *used, size_t *capacity, const char *text, size_t length)
{
    if (*used + length + 1 > *capacity) {
        size_t next = *capacity == 0 ? 256 : *capacity;
        while (*used + length + 1 > next) next *= 2;
        char *grown = realloc(*out, next);
        if (grown == NULL) return false;
        *out = grown;
        *capacity = next;
    }
    memcpy(*out + *used, text, length);
    *used += length;
    (*out)[*used] = '\0';
    return true;
}

static char *rewrite_color_expressions(const char *code)
{
    const size_t length = strlen(code);
    char *out = NULL;
    size_t used = 0, capacity = 0;
    for (size_t i = 0; i < length;) {
        if (code[i] == '/' && i + 1 < length && (code[i + 1] == '/' || code[i + 1] == '*')) {
            const size_t begin = i;
            if (code[i + 1] == '/') {
                i += 2;
                while (i < length && code[i] != '\n') ++i;
            } else {
                i += 2;
                while (i + 1 < length && !(code[i] == '*' && code[i + 1] == '/')) ++i;
                if (i + 1 < length) i += 2;
            }
            if (!script_append(&out, &used, &capacity, code + begin, i - begin)) {
                free(out);
                return NULL;
            }
            continue;
        }
        if (code[i] == '\'' || code[i] == '"' || code[i] == '`') {
            const char quote = code[i];
            const size_t begin = i++;
            while (i < length && code[i] != quote) {
                if (code[i] == '\\' && i + 1 < length) i += 2;
                else ++i;
            }
            if (i < length) ++i;
            if (!script_append(&out, &used, &capacity, code + begin, i - begin)) {
                free(out);
                return NULL;
            }
            continue;
        }
        size_t at = i, left_begin, left_end, right_begin, right_end, base_begin, base_end, scale_begin, scale_end;
        if (script_take_index(code, length, &at, &left_begin, &left_end) &&
            script_take_char(code, length, &at, '+') && script_take_char(code, length, &at, '(') &&
            script_take_index(code, length, &at, &right_begin, &right_end) &&
            script_take_char(code, length, &at, '-') &&
            script_take_index(code, length, &at, &base_begin, &base_end) &&
            script_take_char(code, length, &at, ')') && script_take_char(code, length, &at, '*') &&
            script_take_ident(code, length, &at, &scale_begin, &scale_end)) {
            const char open[] = "__sulfur_mix(", close[] = ")";
            const bool ok = script_append(&out, &used, &capacity, open, sizeof(open) - 1) &&
                script_append(&out, &used, &capacity, code + left_begin, left_end - left_begin) &&
                script_append(&out, &used, &capacity, ",", 1) &&
                script_append(&out, &used, &capacity, code + right_begin, right_end - right_begin) &&
                script_append(&out, &used, &capacity, ",", 1) &&
                script_append(&out, &used, &capacity, code + base_begin, base_end - base_begin) &&
                script_append(&out, &used, &capacity, ",", 1) &&
                script_append(&out, &used, &capacity, code + scale_begin, scale_end - scale_begin) &&
                script_append(&out, &used, &capacity, close, sizeof(close) - 1);
            if (!ok) {
                free(out);
                return NULL;
            }
            i = at;
            continue;
        }
        if (!script_append(&out, &used, &capacity, code + i, 1)) {
            free(out);
            return NULL;
        }
        ++i;
    }
    if (out == NULL && !script_append(&out, &used, &capacity, "", 0)) return NULL;
    return out;
}

static sulfur_status evaluate(x3d_script *script, const char *source, const char *file)
{
    script->callback = NULL;
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_EVALUATE,
        .as.evaluate = {source, strlen(source), file, false}};
    return sulfur_embed_sandbox_submit_request(script->worker, &request);
}

static sulfur_status invoke(x3d_script *script, const char *name, const sulfur_embed_value *value, double timestamp)
{
    script->callback = name;
    const sulfur_embed_value args[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {name, strlen(name)}},
        value != NULL ? *value : (sulfur_embed_value){0},
        {.kind = SULFUR_EMBED_F64, .as.f64 = timestamp},
    };
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_CALL,
        .as.call = {"__sulfur_script.dispatch", NULL, args, sizeof(args)/sizeof(*args)}};
    return sulfur_embed_sandbox_submit_request(script->worker, &request);
}

static sulfur_status restore_fields(x3d_script *script)
{
    script->callback = "restore";
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_CALL,
        .as.call = {"__sulfur_script.restore", NULL, &script->restore, 1}};
    const sulfur_status status = sulfur_embed_sandbox_submit_request(script->worker, &request);
    sulfur_embed_value_release(&script->restore);
    script->restore_pending = false;
    return status;
}

static void fail(x3d_script *script, x3d_script_report report, void *user,
    sulfur_x3d_diagnostic_kind kind, const char *detail,const char *stack)
{
    const sulfur_sandbox_diagnostic diagnostic = sulfur_sandbox_last_diagnostic(script->worker);
    char reason[192];
    if (diagnostic.failure != 0 || diagnostic.system_error != 0)
        sulfur_sandbox_format_diagnostic(&diagnostic,reason,sizeof(reason));
    else snprintf(reason,sizeof(reason),"%s",detail);
    report(user,script->node,kind,NULL,script->source->file,reason,script->callback,stack,script->timestamp,false);
    sulfur_sandbox_cancel(script->worker);
    script->phase = FAILED;
    while (script->head != NULL) pop(script);
}

static void outputs(x3d_script *script, const sulfur_embed_value *result, x3d_script_emit emit,
    x3d_script_report report, void *user)
{
    if (emit == NULL || result->kind != SULFUR_EMBED_ARRAY) return;
    for (size_t i = 0; i < result->as.array.count; ++i) {
        const sulfur_embed_value *row = &result->as.array.items[i];
        if (row->kind != SULFUR_EMBED_ARRAY || row->as.array.count != 2) continue;
        const sulfur_embed_value *fields = row->as.array.items;
        if (fields[0].kind == SULFUR_EMBED_STRING && fields[0].as.string.size == 6U &&
            memcmp(fields[0].as.string.data, "\0state", 6U) == 0 && fields[1].kind == SULFUR_EMBED_ARRAY) {
            sulfur_embed_value retained = {0};
            if (sulfur_embed_value_retain(&fields[1], &retained) == SULFUR_STATUS_SUCCESS) {
                sulfur_embed_value_release(&script->state);
                script->state = retained;
                script->has_state = true;
            }
            continue;
        }
        if (fields[0].kind != SULFUR_EMBED_STRING ||
            memchr(fields[0].as.string.data, '\0', fields[0].as.string.size) != NULL) continue;
        const sulfur_status status = emit(user,script->node,fields[0].as.string.data,&fields[1],script->timestamp);
        if (status != SULFUR_STATUS_SUCCESS) {
            report(user,script->node,status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING :
                SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,fields[0].as.string.data,script->source->file,sulfur_status_string(status),
                script->callback,NULL,script->timestamp,false);
        }
    }
}

static void pump(x3d_script *script, double cascade_time, uint64_t input_order, bool allow_processed,
    x3d_script_emit emit, x3d_script_report report, void *user)
{
    if (script == NULL || script->phase == FAILED) return;
    const sulfur_sandbox_state state = sulfur_sandbox_poll(script->worker);
    if (state == SULFUR_SANDBOX_STOPPED) {
        if (script->phase == FINISHING && sulfur_sandbox_last_diagnostic(script->worker).failure == SULFUR_SANDBOX_OK) {
            script->phase = FAILED;
            return;
        }
        fail(script,report,user,script->phase == START ? SULFUR_X3D_DIAGNOSTIC_DEPENDENCY :
            SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION,"Sandbox worker stopped",NULL);
        return;
    }
    if (state == SULFUR_SANDBOX_CLOSING) {
        return;
    }
    if (state == SULFUR_SANDBOX_STARTING || (script->waiting && state == SULFUR_SANDBOX_PENDING)) {
        if (script->request_timeout != 0 && now() >= script->deadline)
            fail(script,report,user,SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION,"Script request timed out",NULL);
        return;
    }
    if (state == SULFUR_SANDBOX_REPLY) {
        sulfur_embed_value result = {0};
        sulfur_embed_diagnostic diagnostic = {0};
        sulfur_status operation;
        const sulfur_status status = sulfur_embed_sandbox_take_execution(script->worker, &operation, &result, &diagnostic);
        script->waiting = false;
        if (status != SULFUR_STATUS_SUCCESS || operation != SULFUR_STATUS_SUCCESS) {
            if (status == SULFUR_STATUS_SUCCESS && script->closing && script->phase >= IDLE && script->phase != SHUTDOWN) {
                script->phase = IDLE;
                script->running_order = 0;
                sulfur_embed_value_release(&result);
                return;
            }
            if (status == SULFUR_STATUS_SUCCESS && script->phase == SOURCE && script->source->next != NULL &&
                strncmp(diagnostic.message,"SyntaxError:",12) == 0) {
                report(user,script->node,SULFUR_X3D_DIAGNOSTIC_SCRIPT_COMPILATION,"url",script->source->file,
                    diagnostic.message,NULL,diagnostic.detail,script->timestamp,true);
                script->source = script->source->next;
                script->phase = FIELDS;
                sulfur_embed_value_release(&result);
                return;
            }
            const sulfur_x3d_diagnostic_kind kind = diagnostic.kind == SULFUR_EMBED_ERROR_POLICY ?
                SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION : strncmp(diagnostic.message,"SyntaxError:",12) == 0 ?
                SULFUR_X3D_DIAGNOSTIC_SCRIPT_COMPILATION : SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION;
            fail(script,report,user,kind,diagnostic.message[0] != '\0' ? diagnostic.message : "Script execution failed",
                diagnostic.detail);
            sulfur_embed_value_release(&result);
            return;
        }
        if ((script->phase == INITIALIZE || script->phase == RESTORE) && result.kind == SULFUR_EMBED_ARRAY &&
            result.as.array.count == 2) {
            const sulfur_embed_value *items = result.as.array.items;
            script->prepares = items[1].kind == SULFUR_EMBED_BOOL && items[1].as.boolean;
            outputs(script,&items[0],emit,report,user);
        } else if (script->phase >= INITIALIZE && (!script->closing || script->phase == SHUTDOWN))
            outputs(script,&result,emit,report,user);
        sulfur_embed_value_release(&result);
        if (script->phase == SHUTDOWN) {
            if (sulfur_sandbox_close(script->worker) == SULFUR_STATUS_SUCCESS) {
                script->phase = FINISHING;
            } else {
                fail(script,report,user,SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION,"Sandbox worker could not close",NULL);
            }
            return;
        }
        const bool input_reply = script->phase == INPUT;
        if (input_reply && (!script->processed_at_time || script->processed_time != script->timestamp))
            script->processed = true;
        const bool lifecycle_reply = script->phase >= INITIALIZE;
        if (lifecycle_reply) {
            if (script->phase == PREPARE) {
                sulfur_event_release_cascade(script->events,script->prepare_cascade);
                script->prepare_cascade = NULL;
            }
            script->phase = IDLE;
            script->running_order = 0;
        }
        if (lifecycle_reply && !script->closing) return;
    }

    sulfur_status status;
    if (script->phase == START) {
        script->phase = BOOT;
        char prelude[96+sizeof(prelude_start)+sizeof(prelude_browser)+sizeof(prelude_fields)+sizeof(prelude_arrays)+
            sizeof(prelude_dispatch)+sizeof(prelude_matrix)+sizeof(prelude_color)+sizeof(prelude_events)-7];
        const char *const fragments[] = {prelude_start,prelude_browser,prelude_fields,prelude_arrays,
            prelude_dispatch,prelude_matrix,prelude_color,prelude_events};
        /* Multi-field and SFImage lengths follow the policy's node budget rather than a fixed count. */
        size_t used = (size_t)snprintf(prelude, 96, "var __sulfur_script = (()=>{const valueNodes=%zu;",
            script->values.max_nodes);
        for (size_t i = 0; i < sizeof(fragments)/sizeof(*fragments); ++i) {
            const size_t length = strlen(fragments[i]);
            memcpy(prelude+used,fragments[i],length);
            used += length;
        }
        prelude[used] = '\0';
        status = evaluate(script, prelude, "Sulfur ECMAScript binding");
    } else if (script->phase == BOOT && script->binding.name != NULL) {
        script->phase = BROKER;
        const sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
            .as.bind = {&script->binding,1}};
        status = sulfur_embed_sandbox_submit_request(script->worker, &request);
    } else if (script->phase == BOOT || script->phase == BROKER) {
        script->phase = FIELDS;
        const sulfur_embed_request request = {.operation = SULFUR_EMBED_CALL,
            .as.call = {"__sulfur_script.install", NULL, &script->fields, 1}};
        status = sulfur_embed_sandbox_submit_request(script->worker, &request);
    } else if (script->phase == FIELDS) {
        if (script->allow_script != NULL) {
            if (!script->allow_script(script->document_origin, NULL, script->permission_user)) {
                fail(script,report,user,SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,"Script document origin denied",NULL);
                return;
            }
            while (script->source->external && (script->source->origin == NULL ||
                !script->allow_script(script->document_origin, script->source->origin, script->permission_user))) {
                if (script->source->next == NULL) {
                    fail(script,report,user,SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,"Script resource origin denied",NULL);
                    return;
                }
                report(user,script->node,SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,"url",script->source->file,
                    "Script resource origin denied",NULL,NULL,script->timestamp,true);
                script->source = script->source->next;
            }
        }
        script->phase = SOURCE;
        char *rewritten = rewrite_color_expressions(script->source->code);
        status = evaluate(script, rewritten != NULL ? rewritten : script->source->code, script->source->file);
        free(rewritten);
    } else if (script->phase == SOURCE && script->restore_pending) {
        script->phase = INITIALIZE;
        status = restore_fields(script);
    } else if (script->phase == SOURCE) {
        script->phase = INITIALIZE;
        status = invoke(script, "initialize", NULL, script->timestamp);
    } else if (script->closing) {
        script->phase = SHUTDOWN;
        script->timestamp = script->shutdown_at;
        sulfur_event_release_cascade(script->events,script->cascade);
        script->cascade = NULL;
        status = invoke(script, "shutdown", NULL, script->timestamp);
    } else if (script->restore_pending && script->phase == IDLE) {
        script->phase = RESTORE;
        status = restore_fields(script);
    } else if (script->prepare_requested && script->prepare_requested_at <= cascade_time && !script->processed) {
        script->phase = PREPARE;
        sulfur_event_release_cascade(script->events,script->cascade);
        script->cascade = NULL;
        script->timestamp = script->prepare_requested_at;
        script->prepared = true;
        script->prepared_time = script->timestamp;
        script->prepare_requested = false;
        status = invoke(script,"prepareEvents",NULL,script->timestamp);
    } else if (script->head != NULL && script->head->order == input_order &&
        script->head->timestamp == cascade_time &&
        (!script->processed || script->head->timestamp == script->timestamp)) {
        script->timestamp = script->head->timestamp;
        script->running_order = script->head->order;
        if (script->prepares && (!script->prepared || script->prepared_time != script->timestamp)) {
            script->phase = PREPARE;
            script->prepared = true;
            script->prepared_time = script->timestamp;
            status = invoke(script,"prepareEvents",NULL,script->timestamp);
        } else {
            script->phase = INPUT;
            status = invoke(script, script->head->name, &script->head->value, script->timestamp);
            sulfur_event_release_cascade(script->events,script->cascade);
            script->cascade = script->head->cascade;
            script->head->cascade = NULL;
            pop(script);
        }
    } else if (script->processed && allow_processed && script->timestamp == cascade_time) {
        script->phase = PROCESSED;
        script->processed = false;
        script->processed_at_time = true;
        script->processed_time = script->timestamp;
        status = invoke(script, "eventsProcessed", NULL, script->timestamp);
    } else {
        return;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        script->waiting = true;
        script->deadline = now() + script->request_timeout;
    } else fail(script,report,user,SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION,"Script request could not be submitted",NULL);
}

struct script_pump {
    x3d_script *script;
    double cascade_time;
    uint64_t input_order;
    bool allow_processed;
    x3d_script_emit emit;
    x3d_script_report report;
    void *user;
};

static void pump_in_cascade(void *user)
{
    struct script_pump *request = user;
    pump(request->script,request->cascade_time,request->input_order,request->allow_processed,
        request->emit,request->report,request->user);
}

#endif
void x3d_script_pump(x3d_script *script,double cascade_time,uint64_t input_order,bool allow_processed,
    x3d_script_emit emit,x3d_script_report report,void *user)
{
    if (script == NULL) return;
#ifdef _WIN32
    (void)cascade_time; (void)input_order; (void)allow_processed; (void)emit; (void)report; (void)user;
    report(user,script->node,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,"url","","Script worker unavailable","","",script->timestamp,false);
#else
    struct script_pump request = {script,cascade_time,input_order,allow_processed,emit,report,user};
    sulfur_event_in_cascade(script->events,callback_cascade(script),pump_in_cascade,&request);
#endif
}
