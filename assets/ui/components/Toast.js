// SPDX-License-Identifier: MIT
// Top-Right Toast Notification & Confirmation Component (Zero Center Popups)

window.AppToast = (function () {
  let container = null;

  function ensureContainer() {
    if (!container) {
      container = document.getElementById('spToastContainer');
    }
    return container;
  }

  function show({ title = 'Notification', message = '', variant = 'info', duration = 4500 }) {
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
        <div style="font-weight:500; font-size:13px; color:#1e293b;">${escapeHtml(title)}</div>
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

  function confirm({ title = 'Confirm Action', message = '', confirmLabel = 'Confirm', confirmVariant = 'danger', onConfirm }) {
    const root = ensureContainer();
    if (!root) return;

    const toast = document.createElement('div');
    toast.className = `sp-toast sp-toast-${confirmVariant === 'danger' ? 'danger' : 'warning'}`;
    toast.innerHTML = `
      <div style="color:${confirmVariant === 'danger' ? '#dc2626' : '#b45309'}; margin-top:2px; flex-shrink:0;">
        ${window.AppIcon.svg('alert', 18)}
      </div>
      <div style="flex:1; min-width:0;">
        <div style="font-weight:500; font-size:13px; color:#1e293b;">${escapeHtml(title)}</div>
        <div style="font-size:12.5px; color:#475569; margin-top:2px; word-break:break-word;">${escapeHtml(message)}</div>
        <div class="d-flex gap-2 mt-2">
          <button type="button" class="sp-btn sp-btn-${confirmVariant} sp-btn-sm" data-role="yes">${escapeHtml(confirmLabel)}</button>
          <button type="button" class="sp-btn sp-btn-neutral sp-btn-sm" data-role="no">Cancel</button>
        </div>
      </div>
    `;

    const remove = () => {
      if (toast.parentNode) toast.parentNode.removeChild(toast);
    };
    toast.querySelector('[data-role="no"]').addEventListener('click', remove);
    toast.querySelector('[data-role="yes"]').addEventListener('click', () => {
      remove();
      if (typeof onConfirm === 'function') onConfirm();
    });
    root.appendChild(toast);
  }

  function escapeHtml(s) {
    return String(s || '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
  }

  return { show, confirm };
})();
