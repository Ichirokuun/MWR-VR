#include "component/vr/height_measurement.hpp"
#include "component/vr/player_height.hpp"
#include <cassert>
#include <limits>

using namespace vr::player_height::measurement;
int main()
{
	const std::array<float,3> head{0,0,1.65f},left{0,.8f,1.4f},right{0,-.8f,1.4f};
	assert(tpose(head,left,right));
	// The same physical pose remains valid after a 90-degree turn.
	assert(tpose(head,{-.8f,0,1.4f},{.8f,0,1.4f}));
	assert(!tpose(head,{.6f,.2f,1.4f},{.6f,-.2f,1.4f}));
	assert(!tpose(head,left,{0,-.8f,1.1f}));
	assert(!tpose(head,{0,.8f,std::numeric_limits<float>::quiet_NaN()},right));
	hold capture;
	const sample value{1.65f,1.6f,.25f};
	assert(capture.update(true,true,state::holding,value,.1f)==state::release);
	capture.update(false,false,state::holding,value,0);
	for(int i=0;i<10;++i)assert(capture.update(true,true,state::holding,value,.1f)==state::holding);
	assert(capture.progress()>.49f && capture.progress()<.51f);
	// Releasing either trigger or losing pose discards the partial capture.
	assert(capture.update(true,false,state::holding,value,.1f)==state::pose);
	assert(capture.progress()==0);
	capture.update(true,true,state::holding,value,.1f);
	assert(capture.update(true,true,state::floor,value,.1f)==state::floor);
	assert(capture.progress()==0);
	capture.update(true,true,state::holding,value,.1f);
	assert(capture.update(true,true,state::holding,value,2.f)==state::tracking);
	assert(capture.progress()==0);
	for(int i=0;i<20;++i)capture.update(true,true,state::holding,value,.1f);
	assert(capture.progress()==1.f);
	assert(std::abs(capture.average().eye-value.eye)<.001f);
	assert(std::abs(capture.average().span-value.span)<.001f);
	// New capture/focus epochs require another release before counting time.
	capture.reset();
	assert(capture.update(true,true,state::holding,value,.1f)==state::release);
	assert(capture.progress()==0);

	// Cross-validation between floor eye height and T-pose grip span.
	bool used_span = false;
	// Standing on calibrated floor (169 cm, eye 1.58 m, span 1.444 m): keeps exact floor height.
	auto h = vr::player_height::resolve_height_cm(1.58f, 1.444f, &used_span);
	assert(h && *h == 169.f && !used_span);
	// Ape index variation within 16 cm still trusts calibrated floor.
	h = vr::player_height::resolve_height_cm(1.58f, 1.54f, &used_span);
	assert(h && *h == 169.f && !used_span);
	// Seated or miscalibrated Guardian/VDXR floor (eye 1.17 m -> 128 cm) with adult span 1.444 m:
	// falls back to T-pose span (~168 cm) instead of shrinking player to 128 cm.
	h = vr::player_height::resolve_height_cm(1.17f, 1.444f, &used_span);
	assert(h && *h == 168.f && used_span);
	// Very low seated eye (0.95 m, below standing floor min) or missing floor still resolves from span.
	h = vr::player_height::resolve_height_cm(0.95f, 1.444f, &used_span);
	assert(h && *h == 168.f && used_span);
	h = vr::player_height::resolve_height_cm(std::nullopt, 1.50f, &used_span);
	assert(h && *h == 175.f && used_span);
}
