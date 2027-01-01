// SPDX-License-Identifier: MIT
// Left Sidebar Navigation Component

window.AppSidebar = (function () {
  const GROUPS = [
    {
      label: 'System Monitor',
      items: [
        { id: 'overview', title: 'Live Health', icon: 'dashboard', pillId: 'pillOverlap' },
        { id: 'software', title: 'Software & Duplicates', icon: 'package', pillId: 'pillDup' },
        { id: 'services', title: 'Background Services', icon: 'server', pillId: 'pillSvc' },
        { id: 'startup', title: 'Startup Apps', icon: 'zap', pillId: 'pillStartup' },
        { id: 'cron', title: 'Cron Jobs', icon: 'clock', pillId: 'pillCron' }
      ]
    },
    {
      label: 'Diagnostics & Controls',
      items: [
        { id: 'notifications', title: 'Notifications', icon: 'bell', pillId: 'pillNotif' },
        { id: 'storage', title: 'Storage & Cleanup', icon: 'hardDrive', pillId: '' },
        { id: 'logs', title: 'Activity Logs', icon: 'fileText', pillId: 'pillLogs' },
        { id: 'settings', title: 'Settings', icon: 'settings', pillId: '' }
      ]
    }
  ];

  function mount(containerId, onNavigate) {
    const el = document.getElementById(containerId);
    if (!el) return;

    const groupsHtml = GROUPS.map(g => `
      <div class="sp-nav-group-label">${g.label}</div>
      ${g.items.map(item => `
        <button type="button" class="sp-nav-item ${item.id === 'overview' ? 'active' : ''}" data-view="${item.id}">
          <span class="sp-nav-left">
            ${window.AppIcon.svg(item.icon, 16)}
            <span>${item.title}</span>
          </span>
          ${item.pillId ? `<span id="${item.pillId}" class="sp-nav-pill">--</span>` : ''}
        </button>
      `).join('')}
    `).join('');

    el.innerHTML = `
      <div>
        <div class="sp-brand">
          <img id="brandIconImg" src="../icons/syspulse.png" alt="SysPulse" class="sp-brand-icon" onerror="this.style.display='none'; document.getElementById('brandFallbackMark').style.display='inline-flex';" />
          <div id="brandFallbackMark" class="sp-brand-mark" style="display:none;">${window.AppIcon.svg('activity', 18)}</div>
          <div>
            <div class="sp-brand-title">SysPulse</div>
            <div class="sp-brand-sub">Linux System Optimizer</div>
          </div>
        </div>
        ${groupsHtml}
      </div>

      <div class="sp-sidebar-footer">
        <div class="sp-meta-box">
          <div style="color:#1e293b; font-weight:500;" id="sideHostName">Linux Host</div>
          <div id="sideOsLabel">Collecting system info...</div>
        </div>
        <button type="button" class="sp-btn sp-btn-neutral sp-btn-sm w-100" data-bs-toggle="modal" data-bs-target="#licenseModal">
          ${window.AppIcon.svg('shield', 14)}
          <span>MIT License &amp; Info</span>
        </button>
      </div>
    `;

    el.querySelectorAll('.sp-nav-item').forEach(btn => {
      btn.addEventListener('click', () => {
        onNavigate(btn.getAttribute('data-view'));
      });
    });
  }

  function setActive(viewId) {
    document.querySelectorAll('.sp-nav-item').forEach(btn => {
      btn.classList.toggle('active', btn.getAttribute('data-view') === viewId);
    });
  }

  return { mount, setActive };
})();
