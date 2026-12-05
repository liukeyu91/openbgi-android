'use strict';
(function () {
  const byId = (id) => document.getElementById(id);
  const paths = {
    library: 'M3 4h4v16H3z M10 4h4v16h-4z M17 5l4 14',
    guide: 'M3 4c4-1 7 0 9 2 3-2 6-3 9-2v14c-4-1-7 0-9 2-3-2-6-3-9-2z M12 6v14',
    about: 'M12 3a9 9 0 1 0 .01 0z M12 11v6 M12 7v1',
    plus: 'M12 4v16 M4 12h16',
    search: 'M10 3a7 7 0 1 0 .01 0z M15 15l6 6',
    play: 'M7 4l13 8-13 8z',
    more: 'M4 12h1 M11.5 12h1 M19 12h1',
    close: 'M5 5l14 14 M19 5L5 19',
    arrow: 'M5 12h14 M13 6l6 6-6 6',
    sort: 'M4 6h16 M4 12h11 M4 18h6',
    logs: 'M12 3v12 M7 10l5 5 5-5 M4 17v4h16v-4',
    language: 'M2 5h12 M8 2v3 M4 8c1 4 4 7 9 9 M12 5c-1 5-4 9-10 13 M14 21l4-12 4 12 M15 17h6',
    source: 'M8 6l-6 6 6 6 M16 6l6 6-6 6',
  };
  function icon(name) {
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg'),
      path = document.createElementNS(ns, 'path');
    svg.setAttribute('class', 'i');
    svg.setAttribute('viewBox', '0 0 24 24');
    svg.setAttribute('aria-hidden', 'true');
    path.setAttribute('d', paths[name]);
    path.setAttribute('fill', name === 'play' ? 'currentColor' : 'none');
    path.setAttribute('stroke', 'currentColor');
    path.setAttribute('stroke-width', name === 'more' ? '3' : '1.65');
    path.setAttribute('stroke-linecap', 'round');
    path.setAttribute('stroke-linejoin', 'round');
    svg.appendChild(path);
    return svg;
  }
  const el = (tag, cls, text) => {
    const n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text) n.textContent = text;
    return n;
  };
  const send = (action, value) => window.Shelf.send(action, value || '');
  let data,
    words,
    page = 'library',
    query = '',
    byName = false,
    searchOpen = false,
    previousGuide = '';
  function control(button, glyph, label, show) {
    button.textContent = '';
    button.appendChild(icon(glyph));
    button.setAttribute('aria-label', label);
    button.title = label;
    if (show) button.appendChild(el('span', 'action-label', label));
  }
  function navigate(next, notify) {
    const changed = next !== page;
    page = next;
    for (const pair of [
      ['library', 'library'],
      ['guide', 'guidePage'],
      ['about', 'aboutPage'],
    ])
      byId(pair[1]).hidden = pair[0] !== page;
    for (const pair of [
      ['library', 'libraryTab'],
      ['guide', 'guideTab'],
      ['about', 'aboutTab'],
    ]) {
      if (pair[0] === page) byId(pair[1]).setAttribute('aria-current', 'page');
      else byId(pair[1]).removeAttribute('aria-current');
    }
    byId('tabs').dataset.page = page;
    byId('add').hidden = page === 'library' && !data.games.length;
    if (notify) send('page', next);
    if (changed) {
      const active = document.querySelector('main > section:not([hidden])');
      active.classList.remove('enter');
      byId('main').scrollTop = 0;
      const heading = active.querySelector('h1');
      heading.tabIndex = -1;
      heading.focus({ preventScroll: true });
      active.classList.add('enter');
    }
  }
  function setSearch(open, focus) {
    searchOpen = open;
    byId('searchLine').hidden = !open;
    byId('find').setAttribute('aria-expanded', String(open));
    if (focus) (open ? byId('search') : byId('find')).focus();
  }
  // Match the original Android jacket palette (String.hashCode over UTF-16).
  function jacketTone(title) {
    let hash = 0;
    for (let i = 0; i < title.length; i++) hash = (31 * hash + title.charCodeAt(i)) | 0;
    return ['sage', 'clay', 'slate', 'ochre'][hash & 3];
  }

  const initials =
    typeof Intl.Segmenter === 'function'
      ? new Intl.Segmenter(undefined, { granularity: 'grapheme' })
      : null;

  function jacket(game) {
    const art = el('span', 'art ' + jacketTone(game.name));
    art.setAttribute('aria-hidden', 'true');
    const title =
      game.name
        .replace(/^OPENBGI-/i, '')
        .replace(/-TEST$/i, '')
        .trim() || 'O';
    const first = initials
      ? initials.segment(title)[Symbol.iterator]().next().value.segment
      : String.fromCodePoint(title.codePointAt(0));
    const lines = el('span', 'contours');
    for (let i = 0; i < 7; i++) lines.appendChild(el('i'));
    art.appendChild(lines);
    art.appendChild(el('span', 'initial', first));
    if (game.cover) {
      const image = el('img');
      image.alt = '';
      image.loading = 'lazy';
      image.onerror = () => image.remove();
      image.onload = () => art.classList.add('custom');
      image.src = game.cover;
      art.appendChild(image);
    }
    return art;
  }

  function gameTile(game) {
    const tile = el('article', 'tile'),
      launch = el('button', 'name', game.name);
    const playText = words.play_title.replace('{game}', () => game.name);
    launch.setAttribute('aria-label', playText);
    launch.disabled = data.busy;
    launch.onclick = () => send('play', game.id);
    tile.dataset.game = game.id;
    tile.appendChild(jacket(game));
    const caption = el('div', 'caption');
    caption.appendChild(launch);
    caption.appendChild(el('p', 'meta', game.meta));
    caption.appendChild(el('p', 'compat', game.compat));
    tile.appendChild(caption);
    const menu = el('button', 'menu');
    control(
      menu,
      'more',
      words.manage_title.replace('{game}', () => game.name),
      false,
    );
    menu.disabled = data.busy;
    menu.onclick = () => send('manage', game.id);
    tile.appendChild(menu);
    return tile;
  }
  function list() {
    const needle = query.trim().toLocaleLowerCase();
    const games = data.games
      .filter((g) => g.name.toLocaleLowerCase().includes(needle))
      .sort(
        (a, b) => (!byName && b.played - a.played) || a.name.localeCompare(b.name, data.language),
      );
    const gallery = byId('gallery');
    gallery.textContent = '';
    const nodes = document.createDocumentFragment();
    games.forEach((g) => nodes.appendChild(gameTile(g)));
    gallery.appendChild(nodes);
    byId('result').textContent =
      games.length || !data.games.length ? '' : words.no_matches.replace('{game}', () => query);
    control(byId('sort'), 'sort', byName ? words.sort_name : words.sort_recent, true);
  }
  function sortGames() {
    const gallery = byId('gallery');
    const animate =
      !data.reduceMotion &&
      !matchMedia('(prefers-reduced-motion: reduce)').matches &&
      !!gallery.animate;
    const positions = new Map();
    if (animate) {
      for (const tile of gallery.children)
        positions.set(tile.dataset.game, tile.getBoundingClientRect());
    }
    byName = !byName;
    send('sort', byName ? 'name' : 'recent');
    list();
    if (!animate) return;
    for (const tile of gallery.children) {
      const from = positions.get(tile.dataset.game);
      const to = tile.getBoundingClientRect();
      if (
        !from ||
        (to.bottom < 0 && from.bottom < 0) ||
        (to.top > innerHeight && from.top > innerHeight)
      )
        continue;
      const dx = from.left - to.left,
        dy = from.top - to.top;
      if (dx || dy)
        tile.animate(
          [{ transform: 'translate(' + dx + 'px,' + dy + 'px)' }, { transform: 'none' }],
          { duration: 330, easing: 'cubic-bezier(.2,.8,.18,1)' },
        );
    }
  }
  function refreshGuide() {
    const key = JSON.stringify(data.guide);
    if (key === previousGuide) return;
    previousGuide = key;
    const root = byId('chapters');
    root.textContent = '';
    data.guide.forEach((pair, index) => {
      const item = el('details');
      item.open = index === 0;
      item.appendChild(el('summary', null, pair[0]));
      item.appendChild(el('p', null, pair[1]));
      root.appendChild(item);
    });
  }
  function about() {
    byId('aboutPage').querySelector('h1').textContent = words.about_openbgi;
    byId('version').textContent = data.version;
    byId('compat').textContent = words.about_compat;
    const root = byId('aboutLinks');
    root.textContent = '';
    for (const entry of [
      ['language', 'language', words.app_language_button],
      ['logs', 'logs', words.export_runtime_logs],
      ['source', 'source', words.source_code],
    ]) {
      const b = el('button');
      control(b, entry[1], entry[2], true);
      b.appendChild(icon('arrow'));
      b.onclick = () => send(entry[0]);
      root.appendChild(b);
    }
  }
  window.showLibrary = function (model) {
    data = model;
    document.documentElement.classList.toggle('still', !!model.reduceMotion);
    words = model.labels;
    document.documentElement.lang = model.language;
    query = model.search;
    byName = model.byName;
    const recent = model.games.reduce(
      (prev, g) => (g.played > 0 && (!prev || g.played > prev.played) ? g : prev),
      null,
    );
    const feature = document.querySelector('.hero');
    feature.className = 'hero ' + (recent ? jacketTone(recent.name) : 'sage');
    const previous = feature.querySelector('.cover-button');
    if (previous) previous.remove();
    if (recent) {
      const cover = el('button', 'cover-button');
      cover.setAttribute(
        'aria-label',
        words.play_title.replace('{game}', () => recent.name),
      );
      cover.disabled = data.busy;
      cover.onclick = () => send('play', recent.id);
      cover.appendChild(jacket(recent));
      feature.appendChild(cover);
    }
    byId('heroLabel').textContent = recent ? words.last_played : words.tagline;
    byId('heroTitle').textContent = recent ? recent.name : words.shelf_title;
    const action = byId('heroAction');
    if (recent) {
      control(action, 'play', words.play_game, true);
      action.onclick = () => send('play', recent.id);
    } else if (model.games.length) {
      control(action, 'library', words.library, true);
      action.onclick = () => byId('catalogTitle').scrollIntoView();
    } else {
      control(action, 'plus', words.add_game, true);
      action.onclick = () => send('add');
    }
    action.disabled = data.busy;
    byId('catalogTitle').textContent = words.library;
    byId('count').textContent = model.games.length ? model.count : '';
    byId('empty').hidden = model.games.length > 0;
    byId('empty').querySelector('h3').textContent = words.empty_library;
    byId('emptyGuide').textContent = words.guide;
    byId('emptyGuide').appendChild(icon('arrow'));
    byId('home').setAttribute('aria-label', 'OpenBGI — ' + words.library);
    control(byId('libraryTab'), 'library', words.library, true);
    control(byId('guideTab'), 'guide', words.guide, true);
    control(byId('aboutTab'), 'about', words.about, true);
    control(byId('add'), 'plus', words.add_game, true);
    byId('add').disabled = data.busy;
    control(byId('find'), 'search', words.search_games, false);
    control(byId('closeSearch'), 'close', words.cancel, false);
    const search = byId('search');
    search.placeholder = words.search_games;
    search.setAttribute('aria-label', words.search_games);
    search.value = query;
    document.querySelector('.controls').hidden = !model.games.length;
    setSearch(model.games.length > 0 && (searchOpen || !!query), false);
    byId('guidePage').querySelector('h1').textContent = words.guide;
    refreshGuide();
    about();
    list();
    navigate(model.page, false);
  };
  document.addEventListener('pointerdown', (event) => {
    const button = event.target.closest('.primary,.add,.tool,.menu,nav button');
    if (
      !button ||
      button.disabled ||
      !button.animate ||
      !data ||
      data.reduceMotion ||
      matchMedia('(prefers-reduced-motion: reduce)').matches
    )
      return;
    const box = button.getBoundingClientRect();
    const origin = event.clientX - box.left + 'px ' + (event.clientY - box.top) + 'px';
    const pulse = el('span', 'pulse');
    pulse.setAttribute('aria-hidden', 'true');
    button.appendChild(pulse);
    const wave = pulse.animate(
      [
        { clipPath: 'circle(0% at ' + origin + ')', opacity: 0.24 },
        { clipPath: 'circle(145% at ' + origin + ')', opacity: 0 },
      ],
      { duration: 420, easing: 'cubic-bezier(.17,.65,.33,1)' },
    );
    wave.onfinish = wave.oncancel = () => pulse.remove();
    const icon = button.querySelector('.i');
    if (icon && button.matches('.add,.primary')) {
      icon.animate(
        button.matches('.add')
          ? [{ transform: 'rotate(-90deg)' }, { transform: 'rotate(0deg)' }]
          : [
              { transform: 'translateX(-2px)' },
              { transform: 'translateX(3px)', offset: 0.4 },
              { transform: 'none' },
            ],
        { duration: 330, easing: 'cubic-bezier(.18,.85,.32,1.18)' },
      );
    }
  });
  // Short taps can finish before a CSS pressed state reaches the screen.
  document.addEventListener('pointerup', (event) => {
    const button = event.target.closest('button');
    if (
      !button ||
      button.disabled ||
      !button.animate ||
      !data ||
      data.reduceMotion ||
      matchMedia('(prefers-reduced-motion: reduce)').matches
    )
      return;
    const target = button.classList.contains('name')
      ? button.closest('.tile').querySelector('.art')
      : button;
    target.animate(
      [
        { transform: 'scale(.955)' },
        { transform: 'scale(1.012)', offset: 0.58 },
        { transform: 'scale(1)' },
      ],
      { duration: 245, easing: 'cubic-bezier(.22,.78,.3,1)' },
    );
  });
  byId('home').onclick = byId('libraryTab').onclick = () => navigate('library', true);
  byId('guideTab').onclick = byId('emptyGuide').onclick = () => navigate('guide', true);
  byId('aboutTab').onclick = () => navigate('about', true);
  byId('add').onclick = () => send('add');
  byId('sort').onclick = sortGames;
  byId('find').onclick = () => {
    if (searchOpen) byId('closeSearch').click();
    else setSearch(true, true);
  };
  byId('closeSearch').onclick = () => {
    query = '';
    byId('search').value = '';
    send('query', '');
    setSearch(false, true);
    list();
  };
  byId('search').oninput = (e) => {
    query = e.target.value;
    send('query', query);
    list();
  };
  byId('search').onkeydown = (e) => {
    if (e.key === 'Escape') byId('closeSearch').click();
  };
  document.querySelector('.empty-icon').appendChild(icon('library'));
})();
