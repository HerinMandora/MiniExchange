'use strict';

// Each series supplies measured {x,y} points in ascending x order.
function drawPlot(canvas, series, options) {
  const ctx = canvas.getContext('2d');
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return;
  const ratio = window.devicePixelRatio || 1;
  canvas.width = Math.round(w * ratio);
  canvas.height = Math.round(h * ratio);
  ctx.scale(ratio, ratio);
  const groups = series.filter(s => s.points.length);
  const points = groups.flatMap(s => s.points);
  const tooltip = canvas.parentNode.querySelector('.tooltip') || document.createElement('div');
  if (!tooltip.parentNode) {
    tooltip.className = 'tooltip';
    canvas.parentNode.append(tooltip);
  }
  tooltip.hidden = true;
  ctx.font = '11px ui-monospace, monospace';
  ctx.fillStyle = '#696c65';
  if (!points.length) {
    const cursor=canvas.parentNode.querySelector('.cursor');
    if (cursor) cursor.hidden=true;
    delete canvas.dataset.hover;
    canvas.onpointermove = canvas.onkeydown = null;
    ctx.textAlign = 'center';
    ctx.fillText(options.empty || 'Awaiting measurements', w / 2, h / 2);
    return;
  }
  const xmin = Math.min(...points.map(p => p.x)), xmax = Math.max(...points.map(p => p.x));
  const values = points.map(p => p.y);
  const low = options.zero ? 0 : Math.min(...values);
  const high = Math.max(...values);
  const unit = options.minStep || 0.01;
  const roughStep = Math.max((high - low) / 4, unit);
  const magnitude = 10 ** Math.floor(Math.log10(roughStep));
  const step = [1,2,2.5,5,10].map(v => v * magnitude).find(v => v >= roughStep && (!options.integer || Number.isInteger(v)));
  const bottomValue = Math.floor(low / step) * step;
  const topValue = Math.max(bottomValue + step, Math.ceil(high / step) * step);
  const yLabels = [];
  for (let n = 0; n <= Math.round((topValue-bottomValue)/step); n++) yLabels.push(bottomValue+n*step);
  const left = Math.max(37, ...yLabels.map(v => ctx.measureText(options.y(v)).width + 10));
  const right = w - 12, top = 10, bottom = h - 22;
  const x = value => xmin === xmax ? (left+right)/2 : left+(value-xmin)/(xmax-xmin)*(right-left);
  const y = value => bottom-(value-bottomValue)/(topValue-bottomValue)*(bottom-top);
  ctx.lineWidth = 1;
  ctx.textAlign = 'right';
  for (const tick of yLabels) {
    ctx.strokeStyle = '#e4e6e0';
    ctx.beginPath(); ctx.moveTo(left,y(tick)); ctx.lineTo(right,y(tick)); ctx.stroke();
    ctx.fillText(options.y(tick), left-6, y(tick)+4);
  }
  const xs = [...new Set(points.map(p => p.x))].sort((a,b)=>a-b);
  const tickCount = Math.min(xs.length, Math.max(2,Math.min(6,Math.floor((right-left)/75))));
  let previousEdge = -Infinity;
  for (let i=0;i<tickCount;i++) {
    const value = xs[Math.round(i*(xs.length-1)/Math.max(1,tickCount-1))];
    const label = options.x(value), width = ctx.measureText(label).width;
    const pos = Math.max(left,Math.min(w-width-1,x(value)-width/2));
    if (pos < previousEdge+4) continue;
    ctx.textAlign = 'left'; ctx.fillText(label,pos,h-5); previousEdge=pos+width;
  }
  for (const line of groups) {
    const pts=line.points;
    ctx.beginPath(); ctx.moveTo(x(pts[0].x), y(pts[0].y));
    for (let i=1;i<pts.length;i++) {
      const a=pts[i-1], b=pts[i];
      if (line.step==='before') ctx.lineTo(x(a.x),y(b.y));
      if (line.step==='after') ctx.lineTo(x(b.x),y(a.y));
      ctx.lineTo(x(b.x),y(b.y));
    }
    ctx.strokeStyle=line.color || '#252825'; ctx.lineWidth=line.dash ? 1.5 : 1.8;
    ctx.setLineDash(line.dash ? [5,4] : []); ctx.stroke(); ctx.setLineDash([]);
    if (line.fill) {
      ctx.lineTo(x(pts.at(-1).x),bottom); ctx.lineTo(x(pts[0].x),bottom);
      ctx.closePath(); ctx.fillStyle=line.fill; ctx.fill();
    }
    const end=pts.at(-1);
    ctx.fillStyle=line.color || '#252825';
    ctx.beginPath(); ctx.arc(x(end.x),y(end.y),2.5,0,2*Math.PI); ctx.fill();
  }
  // Keep the cursor outside the bitmap so hover updates do not redraw the chart.
  let cursor=canvas.parentNode.querySelector('.cursor');
  if (!cursor) {
    cursor=document.createElement('i'); cursor.className='cursor'; canvas.parentNode.append(cursor);
  }
  function hide() { cursor.hidden=tooltip.hidden=true; delete canvas.dataset.hover; }
  function inspect(value) {
    const nearest=xs.reduce((a,b)=>Math.abs(b-value)<Math.abs(a-value)?b:a);
    canvas.dataset.hover=String(nearest);
    const entries=[];
    for (const line of groups) {
      const p=line.points.find(p=>p.x===nearest);
      if (p) entries.push(p.detail || line.label+' '+options.y(p.y));
    }
    tooltip.textContent=[options.x(nearest),...entries].join('\n');
    tooltip.hidden=cursor.hidden=false;
    cursor.style.cssText=`left:${x(nearest)}px;top:${top}px;height:${bottom-top}px`;
    tooltip.style.left=Math.max(0,Math.min(w-tooltip.offsetWidth,x(nearest)+9))+'px';
    tooltip.style.top=top+'px';
  }
  canvas.tabIndex=0;
  canvas.onpointermove=e=>{
    const offset=e.clientX-canvas.getBoundingClientRect().left;
    if (offset<left || offset>right) { hide();return; }
    inspect(xmin+(offset-left)/(right-left)*(xmax-xmin));
  };
  canvas.onpointerleave=canvas.onblur=hide;
  canvas.onkeydown=e=>{
    if (!['ArrowLeft','ArrowRight'].includes(e.key)) return;
    e.preventDefault();
    const n=xs.indexOf(Number(canvas.dataset.hover));
    inspect(xs[Math.min(xs.length-1,Math.max(0,n+(e.key==='ArrowRight'?1:-1)))]);
  };
  if (canvas.dataset.hover!==undefined) inspect(Number(canvas.dataset.hover)); else hide();
}
