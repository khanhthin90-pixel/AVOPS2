(() => {
  document.documentElement.classList.replace('no-js', 'js');
  const menuButton = document.querySelector('.nav-toggle');
  const navigation = document.getElementById('site-navigation');

  if (menuButton && navigation) {
    const closeMenu = () => {
      menuButton.setAttribute('aria-expanded', 'false');
      navigation.classList.remove('is-open');
    };

    menuButton.addEventListener('click', () => {
      const expanded = menuButton.getAttribute('aria-expanded') === 'true';
      menuButton.setAttribute('aria-expanded', String(!expanded));
      navigation.classList.toggle('is-open', !expanded);
    });

    navigation.addEventListener('click', event => {
      if (event.target instanceof HTMLAnchorElement) closeMenu();
    });
    document.addEventListener('keydown', event => {
      if (event.key === 'Escape') closeMenu();
    });
  }

  const table = document.getElementById('compat-table');
  const search = document.getElementById('compat-search');
  const filterButtons = [...document.querySelectorAll('.compat-filter')];
  const emptyMessage = document.getElementById('compat-empty');
  const directory = document.getElementById('report-cards');
  const rows = table ? [...table.querySelectorAll('tbody tr')] : [];
  let activeStatus = 'All';

  if (!table || !search || !filterButtons.length) return;

  const normalizedStatus = row => (row.dataset.status || '').trim();
  const reportTitle = row => row.querySelector('.game-open')?.textContent.replace(/\s*↗\s*$/, '').trim() || '';
  const getDescription = row => row.cells.length > 3 ? row.cells[3].textContent.trim() : '';

  const renderReportCards = () => {
    if (!directory) return;
    directory.replaceChildren();
    rows.forEach(row => {
      const sourceLink = row.querySelector('.game-open');
      const sourceStatus = row.querySelector('.compat-status');
      if (!sourceLink || !sourceStatus) return;

      const article = document.createElement('article');
      article.className = 'card report-card';

      const title = document.createElement('a');
      title.className = 'report-card-link';
      title.href = sourceLink.getAttribute('href') || '#compatibility';
      title.textContent = reportTitle(row);

      const description = document.createElement('p');
      description.textContent = getDescription(row);

      const status = sourceStatus.cloneNode(true);
      article.append(title, description, status);
      directory.append(article);
    });
  };

  const updateCounts = () => {
    const counts = new Map([['All', rows.length]]);
    rows.forEach(row => {
      const status = normalizedStatus(row);
      counts.set(status, (counts.get(status) || 0) + 1);
    });
    filterButtons.forEach(button => {
      const label = button.dataset.status || 'All';
      const count = button.querySelector('.compat-count');
      if (count) count.textContent = String(counts.get(label) || 0);
    });

    const summary = document.querySelector('[data-report-summary]');
    if (summary) {
      const inGame = counts.get('In-game') || 0;
      const menu = counts.get('Menu') || 0;
      summary.textContent = `${rows.length} reports · ${inGame} In-game · ${menu} Menu`;
    }
    const stats = {
      reports: rows.length,
      ingame: counts.get('In-game') || 0,
      menu: counts.get('Menu') || 0,
    };
    Object.entries(stats).forEach(([name, value]) => {
      const element = document.querySelector(`[data-stat="${name}"]`);
      if (element) element.textContent = String(value);
    });
  };

  const updateResults = () => {
    const query = search.value.trim().toLocaleLowerCase();
    let visible = 0;
    rows.forEach(row => {
      const matchesStatus = activeStatus === 'All' || normalizedStatus(row) === activeStatus;
      const matchesSearch = row.textContent.toLocaleLowerCase().includes(query);
      row.hidden = !(matchesStatus && matchesSearch);
      if (!row.hidden) visible += 1;
    });
    if (emptyMessage) emptyMessage.hidden = visible > 0;
  };

  filterButtons.forEach(button => {
    button.addEventListener('click', () => {
      activeStatus = button.dataset.status || 'All';
      filterButtons.forEach(item => item.setAttribute('aria-pressed', String(item === button)));
      updateResults();
    });
  });
  search.addEventListener('input', updateResults);
  renderReportCards();
  updateCounts();
  updateResults();

  const navLinks = [...document.querySelectorAll('.nav-links a[href^="#"]')];
  const sections = navLinks
    .map(link => ({ link, section: document.querySelector(link.getAttribute('href')) }))
    .filter(item => item.section);
  if ('IntersectionObserver' in window) {
    const observer = new IntersectionObserver(entries => {
      entries.forEach(entry => {
        if (!entry.isIntersecting) return;
        sections.forEach(item => {
          if (item.section === entry.target) item.link.setAttribute('aria-current', 'location');
          else item.link.removeAttribute('aria-current');
        });
      });
    }, { rootMargin: '-28% 0px -62% 0px', threshold: 0 });
    sections.forEach(item => observer.observe(item.section));
  }
})();
