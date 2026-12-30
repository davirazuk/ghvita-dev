// node test/phone_page.js — exercise the embedded page with simulated touches.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const html = fs.readFileSync(__dirname+'/../tools/phone_page.html','utf8');
const nodes = {}, keys = [];
for (const [tag] of html.matchAll(/<(?:div|span|button) [^>]*>/g)) {
    const id = tag.match(/id=(\w+)/), key = tag.match(/data-k=(\d+)/);
    const el = {style:{setProperty(){}},classList:{remove(){},toggle(){}},
        closest(){return this},getBoundingClientRect(){return {left:100,width:100}}};
    if (id) nodes[id[1]] = el;
    if (key) {el.dataset={k:key[1]}; keys[+key[1]]=el}
}
let target, last;
const context = vm.createContext({
    document:{body:{},getElementById:id=>nodes[id],querySelectorAll:q=>q==='.f'?keys.slice(0,5):keys,
        addEventListener(){},elementFromPoint:(x,y)=>y===99?nodes.gap:keys[x]},
    navigator:{},location:{},setInterval(){},
    WebSocket:class {constructor(){target=this;this.readyState=1} send(s){last=s}}
});
vm.runInContext(html.split('<script>')[1].split('</script>')[0],context);
const touch = (touches)=>context.look({touches,preventDefault(){}});
for (const n of [5,4,14,15]) {
    target.onmessage({data:'1 '+n});
    assert.equal(nodes.kick.textContent,n>9?'KICK':'OPEN');
    const visible=keys.slice(0,5).filter(k=>k.style.display!=='none').map(k=>+k.dataset.k);
    assert.deepEqual(visible,n===4?[0,1,3,4]:n===14?[0,1,2,3]:[0,1,2,3,4]);
    touch([0,1,15].map(clientX=>({clientX})));
    assert.equal(last,'8003');
    touch([{clientX:170,clientY:99}]);
    assert.equal(parseInt(last,16),1<<visible[2]);
    nodes.hands.onclick();
    assert.equal(nodes.gap.style.display,'none');
    nodes.hands.onclick();
    assert.equal(nodes.gap.style.display,'');
    target.onmessage({data:'1 0'});
    assert.equal(last,'0000');
    assert.equal(nodes.menu.style.display,'flex');
}
console.log('Phone layouts, chords, gap touches and menu release passed');
