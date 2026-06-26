import { useState, useCallback, useEffect } from 'react';

export default function TradePanel({ market, onPlaceOrder, userBalance }) {
  const [activeTab, setActiveTab] = useState('BUY');
  const [side, setSide] = useState('YES');
  const [price, setPrice] = useState(50);
  const [quantity, setQuantity] = useState(1);

  useEffect(() => {
    if (market?.state === 'IPO' && activeTab === 'SELL') {
      setActiveTab('BUY');
    }
  }, [market?.state, activeTab]);

  useEffect(() => {
    if (market) {
      const currentPrice = side === 'YES' ? market.yes_price : market.no_price;
      setPrice(market.state === 'IPO' ? Math.min(99, currentPrice + 1) : currentPrice);
    }
  }, [market?.id, market?.yes_price, market?.no_price, side, market?.state]);

  const currentMarketPrice = market ? (side === 'YES' ? market.yes_price : market.no_price) : 50;
  const isIpoBidTooLow = market?.state === 'IPO' && activeTab === 'BUY' && price <= currentMarketPrice;
  const isIpoSell = market?.state === 'IPO' && activeTab === 'SELL';

  const totalCost = ((price * quantity) / 100).toFixed(2);
  const potentialProfit = activeTab === 'BUY' 
    ? (((100 - price) * quantity) / 100).toFixed(2)
    : ((price * quantity) / 100).toFixed(2);
  const maxLoss = totalCost;
  const insufficientBalance = parseFloat(totalCost) > userBalance;

  const handleSubmit = useCallback(() => {
    if (!market || insufficientBalance || isIpoBidTooLow || isIpoSell) return;
    onPlaceOrder({
      market_id: market.id,
      user_id: 1,
      side,
      direction: activeTab,
      price_cents: price,
      quantity
    });
  }, [market, side, activeTab, price, quantity, insufficientBalance, onPlaceOrder]);

  if (!market) {
    return (
      <section className="trade-panel glass-card">
        <div className="empty-state">
          <p>💰 Select a market to start trading</p>
        </div>
      </section>
    );
  }

  return (
    <section className="trade-panel glass-card" id="trade-panel">
      <h3 className="trade-panel-header">Trade</h3>

      {/* Buy/Sell Tabs */}
      <div className="tab-group">
        <button
          id="tab-buy"
          className={`tab-btn buy ${activeTab === 'BUY' ? 'active' : ''}`}
          onClick={() => setActiveTab('BUY')}
        >
          BUY
        </button>
        <button
          id="tab-sell"
          className={`tab-btn sell ${activeTab === 'SELL' ? 'active' : ''}`}
          onClick={() => {
            if (market.state !== 'IPO') setActiveTab('SELL');
          }}
          disabled={market.state === 'IPO'}
          title={market.state === 'IPO' ? 'Selling is disabled during IPO phase' : ''}
        >
          SELL {market.state === 'IPO' && '(Locked)'}
        </button>
      </div>

      {/* YES/NO Side Toggle */}
      <div className="side-toggle">
        <button
          id="side-yes"
          className={`side-btn yes ${side === 'YES' ? 'active' : ''}`}
          onClick={() => setSide('YES')}
        >
          ✓ YES
        </button>
        <button
          id="side-no"
          className={`side-btn no ${side === 'NO' ? 'active' : ''}`}
          onClick={() => setSide('NO')}
        >
          ✗ NO
        </button>
      </div>

      {/* Price Input */}
      <div className="input-group">
        <label className="input-label" htmlFor="price-slider">Price (cents)</label>
        <div className="price-input-group">
          <input
            type="range"
            id="price-slider"
            className="price-slider"
            min="1"
            max="99"
            value={price}
            onChange={(e) => setPrice(parseInt(e.target.value))}
          />
          <input
            type="number"
            id="price-input"
            className="price-number-input text-input"
            min="1"
            max="99"
            value={price}
            onChange={(e) => {
              const val = Math.min(99, Math.max(1, parseInt(e.target.value) || 1));
              setPrice(val);
            }}
          />
        </div>
        <div className="probability-display">
          {price}% implied probability • {(100 / price).toFixed(2)}x Multiplier
        </div>
      </div>

      {/* Quantity Input */}
      <div className="input-group">
        <label className="input-label" htmlFor="quantity-input">Shares</label>
        <input
          type="number"
          id="quantity-input"
          className="quantity-input text-input"
          min="1"
          max="9999"
          value={quantity}
          onChange={(e) => {
            const val = Math.min(9999, Math.max(1, parseInt(e.target.value) || 1));
            setQuantity(val);
          }}
        />
      </div>

      {/* Cost Calculator */}
      <div className="cost-calculator">
        <div className="cost-row">
          <span className="cost-label">Total Cost</span>
          <span className="cost-value">${totalCost}</span>
        </div>
        <div className="cost-row">
          <span className="cost-label">Potential Profit</span>
          <span className="cost-value profit">+${potentialProfit}</span>
        </div>
        <div className="cost-row">
          <span className="cost-label">Max Loss</span>
          <span className="cost-value loss">-${maxLoss}</span>
        </div>
      </div>

      {insufficientBalance && (
        <div className="balance-warning">
          ⚠️ Insufficient balance (${userBalance.toFixed(2)} available)
        </div>
      )}
      
      {isIpoBidTooLow && (
        <div className="balance-warning">
          ⚠️ Bid must be higher than the current {currentMarketPrice}¢
        </div>
      )}

      {/* Submit Button */}
      <button
        id="place-order-btn"
        className={`btn-submit ${activeTab.toLowerCase()}`}
        onClick={handleSubmit}
        disabled={insufficientBalance || !market || isIpoBidTooLow || isIpoSell}
      >
        {activeTab === 'BUY' ? '📈' : '📉'} Place {activeTab} Order
      </button>
    </section>
  );
}
