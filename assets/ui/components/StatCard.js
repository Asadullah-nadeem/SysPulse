// SPDX-License-Identifier: MIT
// Reusable KPI StatCard Component

window.AppStatCard = (function () {
  function render({ idVal, idSub, label, icon, value = '--', sub = '--' }) {
    return `
      <div class="col-6 col-md-4 col-xl-2">
        <div class="sp-card p-3 h-100 d-flex flex-column justify-content-between">
          <div class="d-flex align-items-center justify-content-between mb-2">
            <span class="sp-kpi-label">${label}</span>
            <span class="sp-kpi-icon">${window.AppIcon.svg(icon, 16)}</span>
          </div>
          <div>
            <div id="${idVal}" class="sp-kpi-value">${value}</div>
            <div id="${idSub}" class="small text-secondary mt-1">${sub}</div>
          </div>
        </div>
      </div>
    `;
  }

  return { render };
})();
