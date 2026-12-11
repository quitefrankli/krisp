#pragma once

#include "identifications.hpp"


// Told before a renderable is removed or replaced, so references to it can follow.
class RenderableListener
{
public:
	virtual void on_renderable_removed(RenderableID id) = 0;
	virtual void on_renderable_replaced(RenderableID old_id, RenderableID new_id) = 0;

protected:
	~RenderableListener() = default;
};
