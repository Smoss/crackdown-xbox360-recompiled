/* Crackdown Recompiled — 16P/6P Lockstep Planning Docs UI helpers */
(function () {
  // Theme toggle (dark default, persisted)
  const root = document.documentElement;
  const saved = localStorage.getItem('crackdown-mp16-theme');
  if (saved === 'light' || saved === 'dark') {
    root.setAttribute('data-theme', saved);
  }

  function updateThemeButton(btn) {
    const isLight = root.getAttribute('data-theme') === 'light';
    btn.textContent = isLight ? 'Dark Theme' : 'Light Theme';
  }

  document.addEventListener('DOMContentLoaded', () => {
    const themeBtn = document.getElementById('theme-toggle');
    if (themeBtn) {
      updateThemeButton(themeBtn);
      themeBtn.addEventListener('click', () => {
        const next = root.getAttribute('data-theme') === 'light' ? 'dark' : 'light';
        root.setAttribute('data-theme', next);
        localStorage.setItem('crackdown-mp16-theme', next);
        updateThemeButton(themeBtn);
      });
    }

    // Add copy buttons to all <pre> blocks wrapped in .code-wrap
    document.querySelectorAll('.code-wrap').forEach((wrap) => {
      const pre = wrap.querySelector('pre');
      if (!pre || wrap.querySelector('.copy-btn')) return;
      const btn = document.createElement('button');
      btn.className = 'copy-btn';
      btn.type = 'button';
      btn.textContent = 'Copy';
      btn.addEventListener('click', async () => {
        try {
          await navigator.clipboard.writeText(pre.innerText);
          btn.textContent = 'Copied';
          setTimeout(() => { btn.textContent = 'Copy'; }, 1400);
        } catch {
          btn.textContent = 'Failed';
          setTimeout(() => { btn.textContent = 'Copy'; }, 1400);
        }
      });
      wrap.appendChild(btn);
    });

    // Active TOC highlight on scroll
    const tocLinks = Array.from(document.querySelectorAll('.toc a[href^="#"]'));
    if (tocLinks.length) {
      const sections = tocLinks
        .map((a) => ({ link: a, el: document.querySelector(a.getAttribute('href')) }))
        .filter((item) => item.el);

      const onScroll = () => {
        const y = window.scrollY + 120;
        let current = sections[0];
        for (const s of sections) {
          if (s.el.offsetTop <= y) current = s;
        }
        tocLinks.forEach((a) => a.classList.remove('active'));
        if (current) current.link.classList.add('active');
      };
      window.addEventListener('scroll', onScroll, { passive: true });
      onScroll();
    }

    // Phase 2 TU6 Audit Table filtering
    const auditTable = document.getElementById('tu6-audit-table');
    if (auditTable) {
      const searchInput = document.getElementById('audit-search');
      const groupSelect = document.getElementById('audit-group');
      const phaseSelect = document.getElementById('audit-phase');
      const sourceSelect = document.getElementById('audit-source');
      const countEl = document.getElementById('audit-count');
      const rows = Array.from(auditTable.querySelectorAll('tbody tr'));

      const applyFilters = () => {
        const q = (searchInput?.value || '').trim().toLowerCase();
        const grp = groupSelect?.value || 'all';
        const ph = phaseSelect?.value || 'all';
        const src = sourceSelect?.value || 'all';
        let shown = 0;

        for (const row of rows) {
          const matchQ = !q || row.textContent.toLowerCase().includes(q);
          const matchGrp = grp === 'all' || row.dataset.group === grp;
          const matchPh = ph === 'all' || row.dataset.phase === ph;
          const matchSrc = src === 'all' || row.dataset.source === src;
          const ok = matchQ && matchGrp && matchPh && matchSrc;
          row.style.display = ok ? '' : 'none';
          if (ok) shown++;
        }
        if (countEl) {
          countEl.textContent = `Showing ${shown} of ${rows.length} audited TU6 sites`;
        }
      };

      [searchInput, groupSelect, phaseSelect, sourceSelect].forEach((el) => {
        if (el) {
          el.addEventListener('input', applyFilters);
          el.addEventListener('change', applyFilters);
        }
      });
      applyFilters();
    }
  });
})();
