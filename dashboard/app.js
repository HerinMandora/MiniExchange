'use strict';
const $ = id => document.getElementById(id);
const fmt = n => n.toLocaleString('en-US');
const price = ticks => (ticks / 100).toFixed(2);
function tradeValue(t) {
  const cents=BigInt(t.price)*BigInt(t.qty);
  return (cents/100n).toString()+'.'+(cents%100n).toString().padStart(2,'0');
}
const signed = n => (n>0 ? '+' : '')+n.toFixed(2)+'%';
const tone = n => n>0 ? 'up' : n<0 ? 'down' : '';
const us = value => value.toFixed(2);
const timeLabel = ms => (ms/1000).toFixed(1)+'s';
const empty = (cols,text) => `<tr><td class="empty" colspan="${cols}">${text}</td></tr>`;
const tabs = ['market','engine','lab'];
const titles = ['Market terminal','Exchange engine','Performance lab'];
let view='market', selected=0, node=2, state, online=false, busy=false, revision=0;
let history=[], capture=null, captures=[], workloadKey='';
const speeds = [5,20,45,100,250,500,1000];
$('speed').replaceChildren(...speeds.map(v=>new Option(fmt(v)+' orders/s',v)));

function selectTab(name) {
  view=name;
  for (const tab of tabs) {
    const active=tab===name;
    $(tab).hidden=!active;
    $('tab-'+tab).setAttribute('aria-selected',active);
    $('tab-'+tab).tabIndex=active ? 0 : -1;
  }
  $('view-title').textContent=titles[tabs.indexOf(view)];
  if (state) render();
}
tabs.forEach((tab,i)=>{
  $('tab-'+tab).onclick=()=>selectTab(tab);
  $('tab-'+tab).onkeydown=e=>{
    const index={ArrowLeft:(i+2)%3,ArrowRight:(i+1)%3,Home:0,End:2}[e.key];
    if (index===undefined) return;
    e.preventDefault(); selectTab(tabs[index]); $('tab-'+tabs[index]).focus();
  };
});

function setReceipt(text) { $('receipt').textContent=text; }
function ticketFields() {
  const limit=$('order-type').value==='limit';
  $('price-field').hidden=!limit;
  $('limit-price').required=limit;
  $('limit-price').disabled=!limit;
  $('submit-order').textContent='Submit '+$('ticket').elements.side.value+' order';
}
function renderMarket() {
  stats('terminal-stats',[['Orders processed',fmt(state.orders)],['Trades executed',fmt(state.trades)],['Measured rate',fmt(state.rate)+'/s'],['Mean latency',latencyValue(state.avgUs)],['P99 latency',latencyValue(state.p99Us)],['Active traders',fmt(state.traders)]]);
  const stock=state.stocks[selected];
  const nav=$('instruments');
  state.stocks.forEach((s,i)=>{
    const pct=100*(s.last-s.open)/s.open;
    let button=nav.children[i];
    if (!button) {
      button=document.createElement('button'); button.className='instrument';
      button.onclick=()=>{
        selected=i;
        $('limit-price').value=price(state.stocks[i].last);
        render();
      };
      nav.append(button);
    }
    button.setAttribute('aria-pressed',i===selected);
    button.innerHTML=`<strong>${s.symbol}</strong><b>${price(s.last)}</b><small>${s.name}</small><em class="${tone(pct)}">${signed(pct)}</em>`;
  });
  const pct=100*(stock.last-stock.open)/stock.open;
  $('price').textContent='$'+price(stock.last);
  $('change').textContent=signed(pct)+' vs open'; $('change').className=tone(pct);
  $('chart-stock').textContent=stock.symbol+' / '+stock.name;
  $('ticket-stock').textContent=$('tape-symbol').textContent=stock.symbol;
  const bid=stock.bids[0]?.[0], ask=stock.asks[0]?.[0];
  $('bid').textContent=bid ? price(bid) : '—';
  $('ask').textContent=ask ? price(ask) : '—';
  $('spread').textContent=bid && ask ? price(ask-bid) : '—';
  const maxQty=Math.max(1,...[...stock.bids,...stock.asks].map(l=>l[1]));
  function qty(level,side) {
    return level ? `<td class="quantity ${side}" style="--depth:${100*level[1]/maxQty}%">${fmt(level[1])}</td>` : '<td>—</td>';
  }
  $('depth').innerHTML=Array.from({length:10},(_,i)=>{
    const b=stock.bids[i], a=stock.asks[i];
    return `<tr>${qty(b,'bid')}<td class="up">${b?price(b[0]):'—'}</td><td class="down">${a?price(a[0]):'—'}</td>${qty(a,'ask')}</tr>`;
  }).join('');
  $('tape').innerHTML=stock.trades.slice(-10).reverse().map(t=>
    `<tr><td>#${t.id}</td><td class="${t.side==='buy'?'up':'down'}">${t.side}</td><td>${price(t.price)}</td><td>${fmt(t.qty)}</td><td>${tradeValue(t)}</td></tr>`
  ).join('') || empty(5,'Awaiting executions');
}
function marketPlots() {
  const stock=state.stocks[selected];
  const trades=stock.trades.slice(-96).map(t=>({x:t.id,y:t.price,detail:`$${price(t.price)} · ${t.side} ${fmt(t.qty)}`}));
  drawPlot($('chart'),[{points:trades,label:'Price'}],{x:v=>'#'+v,y:price,minStep:1,integer:true,empty:'Awaiting the first execution'});
  const depthSeries=['bids','asks'].map((side,i)=>{
    let sum=0;
    const points=stock[side].map(([x,q])=>({x,y:sum+=q}));
    if (!i) points.reverse();
    return {points,label:i?'Ask shares':'Bid shares',color:i?'#93554f':'#376954',fill:i?'#93554f16':'#37695416',step:i?'after':'before'};
  });
  drawPlot($('depth-chart'),depthSeries,{x:price,y:fmt,minStep:1,integer:true,zero:true,empty:'No displayed liquidity'});
}

function stats(id,entries) {
  $(id).innerHTML=entries.map(([k,v])=>`<div><dt>${k}</dt><dd>${v}</dd></div>`).join('');
}
function latencyValue(n) { return state.samplesNs.length ? us(n)+' µs' : '—'; }
function renderEngine() {
  const nodes=[
    ['Trader threads',state.traders+' active','Seeded trader threads take turns generating orders. Manual submissions enter the same FIFO.'],
    ['Incoming FIFO',state.queueDepth+' / '+state.queueCapacity,'A mutex protects the bounded queue. Producers wait on a condition variable when it fills. Depth counts orders waiting at the instant of the snapshot.'],
    ['Matching engine','1 writer','One matching thread processes arrivals in FIFO order. It validates each order, executes eligible fills and records the result.'],
    ['Order books',state.stocks.length+' symbols','Each symbol has bid and ask price maps. A FIFO list at each price preserves arrival priority.'],
    ['Trade output',fmt(state.trades)+' fills','One incoming order can generate several trades. The engine retains the latest 256 executions per symbol.']
  ];
  nodes.forEach(([label,value],i)=>{
    let b=$('pipeline').children[i];
    if (!b) { b=document.createElement('button'); $('pipeline').append(b); b.onclick=()=>{node=i;renderEngine();}; }
    b.setAttribute('aria-pressed',i===node); b.innerHTML=`<span>${label}</span><strong>${value}</strong>`;
  });
  $('node-detail').textContent=nodes[node][2];
  stats('engine-stats',[['Submitted',fmt(state.submitted)],['Processed',fmt(state.orders)],['Orders with fills',fmt(state.executedOrders)],['Rejected by engine',fmt(state.rejected)],['Trades executed',fmt(state.trades)]]);
  $('events').innerHTML=state.events.slice(-12).reverse().map(e=>{
    const r=e.result;
    const status=e.rejected?'Rejected':r.filled && (r.resting||r.expired)?'Partial fill':r.filled?'Filled':r.resting?'Resting':'Expired';
    return `<tr><td>#${e.seq}</td><td>${e.manual?'Manual':'Trader'}</td><td>${state.stocks[e.stock]?.symbol || '—'}</td><td>${e.side} ${e.type}</td><td>${fmt(e.qty)}</td><td>${fmt(r.filled)}</td><td>${fmt(r.resting)}</td><td>${fmt(r.expired)}</td><td>${status}</td><td>${us(e.latencyNs/1000)}</td></tr>`;
  }).join('') || empty(10,'Awaiting order submissions');
}
function historyLine(label,key,dash=false) {
  return {label,dash,color:dash?'#83867f':'#262925',points:history.filter(p=>p[key]!==null).map(p=>({x:p.time,y:p[key]}))};
}
function ratePlot(id,withTarget) {
  const lines=[historyLine('Actual','rate')];
  if (withTarget) lines.push({...historyLine('Target','target',true),step:'after'});
  drawPlot($(id),lines,{x:timeLabel,y:fmt,zero:true,minStep:1,integer:true});
}
function plots() {
  if (!state) return;
  if (view==='market') marketPlots();
  if (view==='engine') {
    ratePlot('engine-rate',false);
    drawPlot($('engine-latency'),[historyLine('Mean','avg'),historyLine('P99','p99',true)],{x:timeLabel,y:us,zero:true});
  }
  if (view==='lab') ratePlot('lab-rate',true);
}
function renderLab() {
  const key=state.configuredTraders+'/'+state.speed;
  if (workloadKey!==key) {
    $('threads').value=state.configuredTraders; $('target').value=state.speed; workloadKey=key;
  }
  $('seed').textContent='Random seed '+state.seed;
  stats('lab-stats',[['Target rate',fmt(state.speed)+'/s'],['Measured rate',fmt(state.rate)+'/s'],['Mean latency',latencyValue(state.avgUs)],['P99 latency',latencyValue(state.p99Us)],['Active traders',fmt(state.traders)]]);
  const limits=[1000,2000,5000,10000,25000,50000,Infinity], counts=limits.map(()=>0);
  for (const ns of state.samplesNs) ++counts[limits.findIndex(upper=>ns<upper)];
  const max=Math.max(...counts,1);
  const labels=['< 1 µs','1–<2 µs','2–<5 µs','5–<10 µs','10–<25 µs','25–<50 µs','≥ 50 µs'];
  $('sample-count').textContent=fmt(state.samplesNs.length)+' samples';
  $('distribution').innerHTML=counts.map((n,i)=>`<div class="bucket"><span>${labels[i]}</span><div><i style="width:${100*n/max}%"></i></div><b>${fmt(n)}</b></div>`).join('');
  $('captures').innerHTML=captures.map(c=>`<tr><td>${c.time}</td><td>${c.threads}</td><td>${fmt(c.target)}</td><td>${c.rate.toFixed(1)}</td><td>${us(c.avg)}</td><td>${us(c.p99)}</td><td>${fmt(c.count)}</td><td>${(c.ms/1000).toFixed(2)} s</td></tr>`).join('') || empty(8,'No completed captures');
}
function captureProgress(s) {
  if (!capture) return;
  const c=capture, added=s.orders-c.last;
  if (c.revision!==s.revision || c.session!==s.session || added<0 || added>s.samplesNs.length) {
    capture=null;
    $('capture-status').textContent='Capture interrupted by a workload change, reset or missed samples.';
    return;
  }
  if (added) c.samples.push(...s.samplesNs.slice(-added));
  c.last=s.orders;
  const ms=s.elapsedMs-c.start;
  if (ms<c.duration) {
    $('capture-status').textContent=`Capturing · ${(ms/1000).toFixed(1)} s elapsed · ${fmt(c.samples.length)} orders`;
    return;
  }
  capture=null;
  if (!c.samples.length) { $('capture-status').textContent='No completions observed in this interval.'; return; }
  c.samples.sort((a,b)=>a-b);
  const n=c.samples.length;
  captures.unshift({time:c.time,threads:c.threads,target:c.target,count:n,ms,rate:n*1000/ms,
    avg:c.samples.reduce((a,b)=>a+b,0)/n/1000,p99:c.samples[Math.ceil(.99*n)-1]/1000});
  captures=captures.slice(0,12);
  $('capture-status').textContent='Completed captures · latest 12 in this browser tab';
}
function accept(s) {
  if (state && (state.session!==s.session || s.elapsedMs<state.elapsedMs)) {
    history=[]; setReceipt('No manual order submitted.');
  }
  state=s; online=true;
  captureProgress(s);
  const point={time:s.elapsedMs,rate:s.rate,target:s.running?s.speed:0,avg:s.samplesNs.length?s.avgUs:null,p99:s.samplesNs.length?s.p99Us:null};
  if (history.at(-1)?.time===point.time) history.pop();
  history.push(point); history=history.filter(p=>p.time>=s.elapsedMs-120000).slice(-300);
  render();
}
function controls() {
  $('status').textContent=online?(state.running?'Running':'Paused'):'Disconnected';
  $('status').className=online && state.running?'live':'';
  const locked=!online || busy;
  for (const id of ['toggle','reset','speed','submit-order','apply']) $(id).disabled=locked;
  $('capture').disabled=locked || !state?.running || !!capture;
  $('duration').disabled=!!capture;
  if (state) $('toggle').textContent=state.running?'Pause':'Start';
}
function render() {
  if (![...$('speed').options].some(o=>+o.value===state.speed)) $('speed').add(new Option(fmt(state.speed)+' orders/s',state.speed));
  $('speed').value=state.speed;
  controls();
  if (view==='market') renderMarket();
  if (view==='engine') renderEngine();
  if (view==='lab') renderLab();
  plots();
}
async function request(path,post=false) {
  const res=await fetch('/api/'+path,post?{method:'POST',headers:{'X-MiniExchange':'1'}}:{});
  if (!res.ok) throw Error(await res.text() || 'Request failed');
  return res.json();
}
async function poll() {
  const current=revision;
  if (!busy) {
    try {
      const s=await request('state');
      if (current===revision) accept(s);
    } catch { if (current===revision) { online=false;controls(); } }
  }
  setTimeout(poll,500);
}
async function action(fn) {
  if (!online || busy) return;
  busy=true; ++revision; controls(); $('message').hidden=true;
  try { await fn(); }
  catch(e) { $('message').textContent=e.message; $('message').hidden=false; }
  finally { busy=false; controls(); }
}
function command(path) { return action(async()=>accept(await request(path,true))); }
$('toggle').onclick=()=>command(state.running?'pause':'start');
$('reset').onclick=()=>command('reset');
$('speed').onchange=()=>command('speed?value='+$('speed').value);
$('order-type').onchange=()=>{
  if (state && !$('limit-price').value) $('limit-price').value=price(state.stocks[selected].last);
  ticketFields();
};
$('ticket').onchange=ticketFields;
$('ticket').onsubmit=e=>{
  e.preventDefault();
  const s=state.stocks[selected], side=$('ticket').elements.side.value, type=$('order-type').value;
  const cents=type==='market'?0:Math.round(Number($('limit-price').value)*100);
  const query=new URLSearchParams({stock:selected,side,type,price:cents,quantity:$('quantity').valueAsNumber});
  action(async()=>{
    setReceipt('Awaiting matching engine…');
    try {
      const r=await request('order?'+query,true);
      setReceipt(`#${r.id} · ${s.symbol} ${side} · ${fmt(r.filled)} filled · ${fmt(r.resting)} resting · ${fmt(r.expired)} expired`);
    } catch(e) { setReceipt('Order response unavailable: '+e.message); throw e; }
    accept(await request('state'));
  });
};
$('workload').onsubmit=e=>{
  e.preventDefault();
  command('workload?'+new URLSearchParams({traders:$('threads').valueAsNumber,speed:$('target').valueAsNumber}));
};
$('capture').onclick=()=>action(async()=>{
  const s=await request('state'); accept(s);
  if (!s.running) return;
  capture={revision:s.revision,session:s.session,start:s.elapsedMs,last:s.orders,samples:[],
    threads:s.configuredTraders,target:s.speed,duration:1000*Number($('duration').value),time:new Date().toLocaleTimeString()};
  captureProgress(s);
});
let resizeFrame=0;
const resize=new ResizeObserver(()=>{
  cancelAnimationFrame(resizeFrame); resizeFrame=requestAnimationFrame(plots);
});
document.querySelectorAll('.plot').forEach(p=>resize.observe(p));
ticketFields(); poll();
