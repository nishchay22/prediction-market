import { useMemo } from 'react';

function formatRelativeTime(timestamp) {
  const now = new Date();
  const then = new Date(timestamp);
  const diffSec = Math.floor((now - then) / 1000);
  if (diffSec < 60) return `${diffSec}s ago`;
  if (diffSec < 3600) return `${Math.floor(diffSec / 60)}m ago`;
  if (diffSec < 86400) return `${Math.floor(diffSec / 3600)}h ago`;
  return `${Math.floor(diffSec / 86400)}d ago`;
}

export default function TradeHistory({ trades }) {
  const sortedTrades = useMemo(() => 
    [...trades].sort((a, b) => new Date(b.timestamp) - new Date(a.timestamp)),
    [trades]
  );

  return (
    <section className="trade-history">
      <h2 className="section-header">📊 Recent Trades</h2>
      {sortedTrades.length === 0 ? (
        <div className="empty-state">No recent trades</div>
      ) : (
        <div className="trade-list">
          {sortedTrades.map((trade, index) => (
            <div
              key={trade.id}
              id={`trade-item-${trade.id}`}
              className={`trade-item ${index === 0 ? 'slide-in' : ''}`}
            >
              <span className={`trade-side-badge ${trade.side.toLowerCase()}`}>
                {trade.side}
              </span>
              <span className="trade-price">${(trade.price / 100).toFixed(2)}</span>
              <span className="trade-quantity">{trade.quantity.toLocaleString()} shares</span>
              <span className="trade-time">{formatRelativeTime(trade.timestamp)}</span>
            </div>
          ))}
        </div>
      )}
    </section>
  );
}
