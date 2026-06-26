import { useMemo } from 'react';

export default function OrderBook({ orderbook, market }) {
  const processedData = useMemo(() => {
    if (!orderbook) return { bids: [], asks: [], spread: 0 };

    const bids = [...orderbook.bids]
      .sort((a, b) => b.price - a.price)
      .reduce((acc, row) => {
        const cumQty = (acc.length > 0 ? acc[acc.length - 1].cumQty : 0) + row.quantity;
        acc.push({ ...row, cumQty });
        return acc;
      }, []);

    const asks = [...orderbook.asks]
      .sort((a, b) => a.price - b.price)
      .reduce((acc, row) => {
        const cumQty = (acc.length > 0 ? acc[acc.length - 1].cumQty : 0) + row.quantity;
        acc.push({ ...row, cumQty });
        return acc;
      }, []);

    const maxCumQty = Math.max(
      bids.length > 0 ? bids[bids.length - 1].cumQty : 0,
      asks.length > 0 ? asks[asks.length - 1].cumQty : 0,
      1
    );

    const bestBid = bids.length > 0 ? bids[0].price : 0;
    const bestAsk = asks.length > 0 ? asks[0].price : 0;
    const spread = bestAsk - bestBid;

    return {
      bids: bids.map(b => ({ ...b, depthPct: (b.cumQty / maxCumQty) * 100 })),
      asks: asks.map(a => ({ ...a, depthPct: (a.cumQty / maxCumQty) * 100 })),
      spread,
      bestBid,
      bestAsk
    };
  }, [orderbook]);

  if (!market) {
    return (
      <section className="orderbook glass-card">
        <div className="empty-state">
          <p>📊 Select a market to view the order book</p>
        </div>
      </section>
    );
  }

  return (
    <section className="orderbook glass-card" id="orderbook-panel">
      <header className="orderbook-header">
        <div>
          <h2 className="orderbook-title">{market.title}</h2>
          <span className="orderbook-subtitle">Order Book</span>
        </div>
        <div className="orderbook-probability">
          {market.yes_price}%
        </div>
      </header>

      <div className="orderbook-container">
        {/* Bids side */}
        <div className="orderbook-side orderbook-bids">
          <div className="orderbook-labels">
            <span>Price</span>
            <span style={{ textAlign: 'right' }}>Qty</span>
          </div>
          {processedData.bids.map((row, i) => (
            <div key={`bid-${row.price}`} className="orderbook-row" id={`bid-row-${i}`}>
              <div className="depth-bar bid" style={{ width: `${row.depthPct}%` }} />
              <span className="orderbook-price bid">${(row.price / 100).toFixed(2)}</span>
              <span className="orderbook-quantity">{row.quantity.toLocaleString()}</span>
            </div>
          ))}
        </div>

        {/* Spread indicator */}
        <div className="spread-indicator">
          <span className="spread-label">Spread</span>
          <span className="spread-value">{processedData.spread}¢</span>
        </div>

        {/* Asks side */}
        <div className="orderbook-side orderbook-asks">
          <div className="orderbook-labels">
            <span>Price</span>
            <span style={{ textAlign: 'right' }}>Qty</span>
          </div>
          {processedData.asks.map((row, i) => (
            <div key={`ask-${row.price}`} className="orderbook-row" id={`ask-row-${i}`}>
              <div className="depth-bar ask" style={{ width: `${row.depthPct}%` }} />
              <span className="orderbook-price ask">${(row.price / 100).toFixed(2)}</span>
              <span className="orderbook-quantity">{row.quantity.toLocaleString()}</span>
            </div>
          ))}
        </div>
      </div>
    </section>
  );
}
