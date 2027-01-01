// SPDX-License-Identifier: MIT
// Top-Right Toast Notification Component

window.AppToast = (function () {
  let container = null;

  function ensureContainer() {
    if (!container) {
      container = document.getElementById('spToastContainer');
    }
    return container;
  }

  function show({ title = 'Notification', message = '', variant = 'info', duration = 4200 }) {
    const root = ensureContainer();
    if (!root) return;

    const iconMap = {
      success: { name: 'check', color: '#15803d' },
      danger: { name: 'alert', color: '#dc2626' },
      warning: { name: 'alert', color: '#b45309' },
      info: { name: 'activity', color: '#0f766e' }
    };
    const meta = iconMap[variant] || iconMap.info;

    const toast = document.createElement('div');
    toast.className = `sp-toast sp-toast-${variant}`;
    toast.innerHTML = `
      <div style="color:${meta.color}; margin-top:2px; flex-shrink:0;">
        ${window.AppIcon.svg(meta.name, 18)}
      </div>
      <div style="flex:1; min-width:0;">
        <div style="font-weight:600; font-size:13px; color:#1e293b;">${escapeHtml(title)}</div>
        ${message ? `<div style="font-size:12.5px; color:#475569; margin-top:2px; word-break:break-word;">${escapeHtml(message)}</div>` : ''}
      </div>
      <button type="button" class="btn-close btn-sm" aria-label="Close" style="font-size:10px; margin-top:2px;"></button>
    `;

    const closeBtn = toast.querySelector('.btn-close');
    const remove = () => {
      if (toast.parentNode) toast.parentNode.removeChild(toast);
    };
    closeBtn.addEventListener('click', remove);
    root.appendChild(toast);

    if (duration > 0) {
      setTimeout(remove, duration);
    }
  }

  function escapeHtml(s) {
    return String(s || '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  }

  return { show };
})();
