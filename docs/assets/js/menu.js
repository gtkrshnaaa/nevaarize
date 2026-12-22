/**
 * Nevaarize Documentation Navigation
 * Responsive sidebar drawer, keyboard shortcuts, and navigation filtering.
 */

(function() {
    'use strict';

    const body = document.body;
    const menuToggle = document.getElementById('menuToggle');
    const overlay = document.getElementById('sidebarOverlay');
    const sidebar = document.getElementById('docsSidebar');
    const navFilter = document.getElementById('navFilter');
    const navEmpty = document.getElementById('navEmpty');

    function closeMenu() {
        if (!sidebar) return;
        sidebar.classList.remove('open');
        if (overlay) overlay.classList.remove('active');
        if (menuToggle) {
            menuToggle.setAttribute('aria-expanded', 'false');
            menuToggle.setAttribute('aria-label', 'Open documentation navigation');
        }
        body.style.overflow = '';
    }

    function openMenu() {
        if (!sidebar) return;
        sidebar.classList.add('open');
        if (overlay) overlay.classList.add('active');
        if (menuToggle) {
            menuToggle.setAttribute('aria-expanded', 'true');
            menuToggle.setAttribute('aria-label', 'Close documentation navigation');
        }
        body.style.overflow = 'hidden';
    }

    if (menuToggle && sidebar && overlay) {
        menuToggle.addEventListener('click', function(event) {
            event.preventDefault();
            event.stopPropagation();
            if (sidebar.classList.contains('open')) closeMenu();
            else openMenu();
        });

        overlay.addEventListener('click', closeMenu);

        sidebar.querySelectorAll('.nav-link').forEach(function(link) {
            link.addEventListener('click', function() {
                if (window.matchMedia('(max-width: 1024px)').matches) closeMenu();
            });
        });

        document.addEventListener('keydown', function(event) {
            if (event.key === 'Escape' && sidebar.classList.contains('open')) {
                closeMenu();
                menuToggle.focus();
            }
        });

        window.addEventListener('resize', function() {
            if (window.innerWidth > 1024 && sidebar.classList.contains('open')) closeMenu();
        });
    }

    if (navFilter && sidebar && navEmpty) {
        const sections = Array.from(sidebar.querySelectorAll('.nav-section'));

        function applyFilter() {
            const query = navFilter.value.trim().toLowerCase();
            let visibleCount = 0;
            sections.forEach(function(section) {
                const items = Array.from(section.querySelectorAll('.nav-list li'));
                let sectionCount = 0;
                items.forEach(function(item) {
                    const matches = !query || item.textContent.toLowerCase().includes(query);
                    item.hidden = !matches;
                    if (matches) sectionCount++;
                });
                section.hidden = sectionCount === 0;
                visibleCount += sectionCount;
            });
            navEmpty.hidden = visibleCount !== 0;
        }

        navFilter.addEventListener('input', applyFilter);
        document.addEventListener('keydown', function(event) {
            const target = event.target;
            const typing = target && (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA' || target.isContentEditable);
            if (event.key === '/' && !typing && !event.metaKey && !event.ctrlKey && !event.altKey) {
                event.preventDefault();
                navFilter.focus();
                navFilter.select();
            }
            if (event.key === 'Escape' && document.activeElement === navFilter) {
                if (navFilter.value) {
                    navFilter.value = '';
                    applyFilter();
                } else {
                    navFilter.blur();
                }
            }
        });
    }
})();
