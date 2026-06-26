import { useState, useEffect } from 'react';

function CountdownTimer({ endTime }) {
  const [timeLeft, setTimeLeft] = useState('');

  useEffect(() => {
    const update = () => {
      const now = new Date();
      const end = new Date(endTime);
      const diff = end - now;
      if (diff <= 0) {
        setTimeLeft('Expired');
        return;
      }
      const mins = Math.floor(diff / 60000);
      const secs = Math.floor((diff % 60000) / 1000);
      setTimeLeft(`${String(mins).padStart(2, '0')}:${String(secs).padStart(2, '0')}`);
    };
    update();
    const interval = setInterval(update, 1000);
    return () => clearInterval(interval);
  }, [endTime]);

  return <span className="countdown-timer">⏳ {timeLeft}</span>;
}

function formatVolume(vol) {
  if (vol >= 1000000) return `$${(vol / 1000000).toFixed(1)}M`;
  if (vol >= 1000) return `$${(vol / 1000).toFixed(1)}K`;
  return `$${vol}`;
}

export default function MarketDashboard({ markets, selectedMarket, onSelectMarket, currentUser, onResolveMarket }) {
  const sortedMarkets = [...markets].sort((a, b) => b.volume - a.volume);
  const maxVolume = Math.max(...markets.map(m => m.volume), 1);

  return (
    <section className="market-dashboard">
      <h2 className="section-header fire-header">🔥 Trending Markets</h2>
      <div className="market-list">
        {sortedMarkets.map(market => (
          <article
            key={market.id}
            id={`market-card-${market.id}`}
            className={`market-card glass-card ${
              selectedMarket?.id === market.id ? 'selected' : ''
            } ${market.state === 'IPO' ? 'ipo' : ''}`}
            onClick={() => onSelectMarket(market)}
            role="button"
            tabIndex={0}
            onKeyDown={(e) => e.key === 'Enter' && onSelectMarket(market)}
          >
            <div className="market-card-header">
              <h3 className="market-card-title">{market.title}</h3>
              <span className={`market-badge ${market.state.toLowerCase()}`}>
                <span className="badge-dot"></span>
                {market.state}
              </span>
            </div>
            <div className="market-card-body">
              <div className="price-display">
                <span className="price-tag">
                  <span className="price-label">YES</span>
                  <span className="price-yes">{market.yes_price}¢</span>
                </span>
                <span className="price-tag">
                  <span className="price-label">NO</span>
                  <span className="price-no">{market.no_price}¢</span>
                </span>
              </div>
              {market.state === 'IPO' && market.ipo_end_time && (
                <CountdownTimer endTime={market.ipo_end_time} />
              )}
            </div>
            <div className="market-card-footer">
              <div className="volume-info">
                <span className="volume-label">{formatVolume(market.volume)} vol</span>
                <div className="volume-bar">
                  <div
                    className="volume-fill"
                    style={{ width: `${(market.volume / maxVolume) * 100}%` }}
                  />
                </div>
              </div>
              
              {currentUser && market.creator_id === currentUser.id && (
                <div className="admin-actions">
                  {market.state === 'IPO' && (
                    <button 
                      className="btn-admin"
                      onClick={(e) => { e.stopPropagation(); onResolveMarket(market.id, 'OPEN'); }}
                      title="Go Live"
                    >
                      🚀 Go Live
                    </button>
                  )}
                  {market.state === 'OPEN' && (
                    <>
                      <button 
                        className="btn-admin yes"
                        onClick={(e) => { e.stopPropagation(); onResolveMarket(market.id, 'YES'); }}
                      >
                        ✅ Res YES
                      </button>
                      <button 
                        className="btn-admin no"
                        onClick={(e) => { e.stopPropagation(); onResolveMarket(market.id, 'NO'); }}
                      >
                        ❌ Res NO
                      </button>
                    </>
                  )}
                </div>
              )}
            </div>
          </article>
        ))}
      </div>
    </section>
  );
}
