(function () {
  // Layout self-check: this deck is reviewed by measurement, not by eye.
  function rects(sel) {
    return Array.prototype.map.call(document.querySelectorAll(sel), function (el) {
      var r = el.getBoundingClientRect();
      return { el: el, r: r, t: (el.textContent || '').trim().slice(0, 34) };
    });
  }
  function hits(a, b) {
    return !(a.right <= b.left || a.left >= b.right || a.bottom <= b.top || a.top >= b.bottom);
  }
  var labels = rects('svg text'), wires = rects('svg line.wire'), bad = [], i, j;
  for (i = 0; i < labels.length; i++) {
    for (j = i + 1; j < labels.length; j++) {
      if (hits(labels[i].r, labels[j].r)) bad.push('text+text:' + labels[i].t + ' / ' + labels[j].t);
    }
    for (j = 0; j < wires.length; j++) {
      var w = wires[j].r;
      if (hits(labels[i].r, {left: w.left, right: w.right, top: w.top - 3, bottom: w.bottom + 3})) {
        bad.push('text+wire:' + labels[i].t);
      }
    }
  }
  var tiny = [];
  Array.prototype.forEach.call(document.querySelectorAll('body *'), function (el) {
    if (!el.textContent || !el.textContent.trim()) return;
    if (el.children.length) return;
    var fs = parseFloat(getComputedStyle(el).fontSize);
    if (fs < 12) tiny.push(el.tagName + ':' + fs);
  });
  var over = document.documentElement.scrollWidth - document.documentElement.clientWidth;
  document.title = 'DIAG ' + location.pathname.split('/').pop() +
    ' | collisions=' + bad.length + (bad.length ? ' [' + bad.slice(0, 4).join(' ;; ') + ']' : '') +
    ' | overflow=' + over + ' | tiny=' + tiny.length +
    ' | h=' + Math.round(document.querySelector('.page').getBoundingClientRect().height);
})();
