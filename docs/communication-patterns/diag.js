(function () {
  // This deck is reviewed by measurement, not by eye: no model in the loop here takes image input.
  function rects(sel) {
    return Array.prototype.map.call(document.querySelectorAll(sel), function (el) {
      var r = el.getBoundingClientRect();
      return { r: r, t: (el.textContent || '').trim().slice(0, 30) };
    });
  }
  function hits(a, b) {
    return !(a.right <= b.left || a.left >= b.right || a.bottom <= b.top || a.top >= b.bottom);
  }
  var labels = rects('svg text'), wires = rects('svg line.wire'), cells = rects('td'), bad = [], i, j;
  function pair(list) {
    for (i = 0; i < list.length; i++)
      for (j = i + 1; j < list.length; j++)
        if (hits(list[i].r, list[j].r)) bad.push(list[i].t + ' / ' + list[j].t);
  }
  pair(labels); pair(cells);
  for (i = 0; i < labels.length; i++)
    for (j = 0; j < wires.length; j++) {
      var w = wires[j].r;
      if (hits(labels[i].r, {left: w.left, right: w.right, top: w.top - 3, bottom: w.bottom + 3}))
        bad.push('on-wire:' + labels[i].t);
    }
  var tiny = 0;
  Array.prototype.forEach.call(document.querySelectorAll('body *'), function (el) {
    if (!el.children.length && el.textContent && el.textContent.trim() &&
        parseFloat(getComputedStyle(el).fontSize) < 12) tiny++;
  });
  var over = document.documentElement.scrollWidth - document.documentElement.clientWidth;
  var h = Math.round(document.querySelector('.page').getBoundingClientRect().height);
  document.title = 'DIAG ' + location.pathname.split('/').pop() +
    ' | collisions=' + bad.length + (bad.length ? ' [' + bad.slice(0, 3).join(' ;; ') + ']' : '') +
    ' | overflow=' + over + ' | tiny=' + tiny + ' | h=' + h;
})();
